// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "loom/serve/service/text/logprobs.h"

#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "iree/testing/gtest.h"
#include "iree/testing/status_matchers.h"
#include "iree/tokenizer/decoder/byte_level.h"
#include "iree/tokenizer/tokenizer_test_util.h"

namespace {

using iree::tokenizer::testing::BuildTokenizer;
using iree::tokenizer::testing::CreateBPEModelIgnoreMerges;
using iree::tokenizer::testing::CreateWhitespaceSegmenter;
using iree::tokenizer::testing::ScopedBuilder;
using iree::tokenizer::testing::ScopedVocab;
using iree::tokenizer::testing::ScopedVocabBuilder;

loom_serve_text_logprob_t Compute(const std::vector<float>& logits,
                                  int32_t token) {
  loom_serve_text_logprob_t logprob;
  loom_serve_text_logprob_compute(
      iree_make_const_byte_span(logits.data(), logits.size() * sizeof(float)),
      token, &logprob);
  return logprob;
}

TEST(LogprobComputeTest, NormalizesAndOrdersAlternatives) {
  const auto logprob = Compute({0.0f, 1.0f, 2.0f}, 1);
  const double normalizer = std::log(1.0 + std::exp(1.0) + std::exp(2.0));
  EXPECT_NEAR(logprob.logprob, 1.0 - normalizer, 1e-6);
  ASSERT_EQ(logprob.count, 3u);
  EXPECT_EQ(logprob.top_tokens[0], 2);
  EXPECT_EQ(logprob.top_tokens[1], 1);
  EXPECT_EQ(logprob.top_tokens[2], 0);
  EXPECT_NEAR(logprob.top_logprobs[0], 2.0 - normalizer, 1e-6);
  EXPECT_NEAR(logprob.top_logprobs[1], 1.0 - normalizer, 1e-6);
  EXPECT_NEAR(logprob.top_logprobs[2], 0.0 - normalizer, 1e-6);
}

TEST(LogprobComputeTest, LargeLogitsStayFinite) {
  const auto logprob = Compute({1000.0f, 1000.0f, -1000.0f}, 0);
  EXPECT_NEAR(logprob.logprob, std::log(0.5), 1e-6);
  ASSERT_EQ(logprob.count, 3u);
  EXPECT_NEAR(logprob.top_logprobs[2], -2000.0 + std::log(0.5), 1e-3);
}

TEST(LogprobComputeTest, EqualLogitsOrderByTokenAndNonFiniteAreSkipped) {
  const float infinity = std::numeric_limits<float>::infinity();
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const auto logprob = Compute({nan, 3.0f, -infinity, 3.0f, infinity}, 3);
  EXPECT_NEAR(logprob.logprob, std::log(0.5), 1e-6);
  ASSERT_EQ(logprob.count, 2u);
  EXPECT_EQ(logprob.top_tokens[0], 1);
  EXPECT_EQ(logprob.top_tokens[1], 3);
}

TEST(LogprobComputeTest, KeepsOnlyTheMostLikelyAlternatives) {
  // Ascending logits make every later token displace the retained minimum.
  std::vector<float> logits(LOOM_SERVE_TEXT_TOP_LOGPROBS_CAPACITY + 12);
  for (size_t i = 0; i < logits.size(); ++i) {
    logits[i] = (float)i;
  }
  const auto logprob = Compute(logits, 0);
  ASSERT_EQ(logprob.count, (uint32_t)LOOM_SERVE_TEXT_TOP_LOGPROBS_CAPACITY);
  for (uint32_t i = 0; i < logprob.count; ++i) {
    EXPECT_EQ(logprob.top_tokens[i], (int32_t)(logits.size() - 1 - i));
    if (i) {
      EXPECT_LT(logprob.top_logprobs[i], logprob.top_logprobs[i - 1]);
    }
  }
  EXPECT_LT(logprob.logprob, logprob.top_logprobs[logprob.count - 1]);
}

TEST(LogprobComputeTest, UnpublishedSelectionsHaveNoDistribution) {
  const float infinity = std::numeric_limits<float>::infinity();
  EXPECT_EQ(Compute({0.0f, 1.0f}, 2).count, 0u);
  EXPECT_EQ(Compute({0.0f, 1.0f}, -1).count, 0u);
  EXPECT_EQ(Compute({0.0f, -infinity}, 1).count, 0u);
  EXPECT_EQ(Compute({}, 0).count, 0u);
}

TEST(LogprobComputeTest, RowsNeedNoAlignment) {
  const float logits[2] = {0.0f, 0.0f};
  std::vector<uint8_t> storage(sizeof(logits) + 1);
  std::memcpy(storage.data() + 1, logits, sizeof(logits));
  loom_serve_text_logprob_t logprob;
  loom_serve_text_logprob_compute(
      iree_make_const_byte_span(storage.data() + 1, sizeof(logits)), 1,
      &logprob);
  EXPECT_EQ(logprob.count, 2u);
  EXPECT_NEAR(logprob.logprob, std::log(0.5), 1e-6);
}

class LogprobEncodeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ScopedVocabBuilder vocab_builder;
    vocab_builder.AddToken(0, "Hello");
    vocab_builder.AddToken(1, "\xC4\xA0world");  // Byte-level " world".
    vocab_builder.AddToken(2, "\"");
    vocab_builder.AddToken(3, "\xC3\x83");  // Byte C3: an incomplete character.
    vocab_builder.AddToken(4, long_text_.c_str());
    ScopedVocab vocab = vocab_builder.Build();
    ScopedBuilder builder;
    iree_tokenizer_builder_set_segmenter(builder.get(),
                                         CreateWhitespaceSegmenter());
    iree_tokenizer_builder_set_model(builder.get(),
                                     CreateBPEModelIgnoreMerges(vocab.get()));
    iree_tokenizer_builder_set_vocab(builder.get(), vocab.release());
    iree_tokenizer_decoder_t* decoder = nullptr;
    IREE_ASSERT_OK(iree_tokenizer_decoder_byte_level_allocate(
        iree_allocator_system(), &decoder));
    iree_tokenizer_builder_set_decoder(builder.get(), decoder);
    tokenizer_ = BuildTokenizer(builder.get());
    ASSERT_NE(tokenizer_, nullptr);
    iree_string_builder_initialize(iree_allocator_system(), &output_);
  }
  void TearDown() override {
    iree_string_builder_deinitialize(&output_);
    iree_tokenizer_free(tokenizer_);
  }
  std::string Output() const {
    const auto view = iree_string_builder_view(&output_);
    return std::string(view.data, view.size);
  }

  // Exceeds the encoder's inline decode storage.
  const std::string long_text_ = std::string(100, 'a');
  // Byte-level tokenizer whose tokens decode alone.
  iree_tokenizer_t* tokenizer_ = nullptr;
  // Owned output from the production encoder.
  iree_string_builder_t output_;
};

TEST_F(LogprobEncodeTest, ItemListsRequestedAlternatives) {
  const loom_serve_text_logprob_t logprob = {
      .logprob = -1.5f,
      .count = 3,
      .top_tokens = {0, 1, 2},
      .top_logprobs = {-0.5f, -1.5f, -2.25f},
  };
  IREE_ASSERT_OK(loom_serve_text_logprob_encode(
      tokenizer_, 1, &logprob, 2, iree_allocator_system(), &output_));
  EXPECT_EQ(Output(),
            "{\"token\":\" world\",\"logprob\":-1.5,"
            "\"bytes\":[32,119,111,114,108,100],\"top_logprobs\":["
            "{\"token\":\"Hello\",\"logprob\":-0.5,"
            "\"bytes\":[72,101,108,108,111]},"
            "{\"token\":\" world\",\"logprob\":-1.5,"
            "\"bytes\":[32,119,111,114,108,100]}]}");
}

TEST_F(LogprobEncodeTest, AlternativesClampToThePublishedCount) {
  const loom_serve_text_logprob_t logprob = {
      .logprob = -0.25f,
      .count = 1,
      .top_tokens = {2},
      .top_logprobs = {-0.25f},
  };
  IREE_ASSERT_OK(loom_serve_text_logprob_encode(
      tokenizer_, 2, &logprob, 20, iree_allocator_system(), &output_));
  EXPECT_EQ(Output(),
            "{\"token\":\"\\\"\",\"logprob\":-0.25,\"bytes\":[34],"
            "\"top_logprobs\":[{\"token\":\"\\\"\",\"logprob\":-0.25,"
            "\"bytes\":[34]}]}");
}

TEST_F(LogprobEncodeTest, NoAlternativesRequested) {
  const loom_serve_text_logprob_t logprob = {
      .logprob = 0.0f,
      .count = 1,
      .top_tokens = {0},
      .top_logprobs = {0.0f},
  };
  IREE_ASSERT_OK(loom_serve_text_logprob_encode(
      tokenizer_, 0, &logprob, 0, iree_allocator_system(), &output_));
  EXPECT_EQ(Output(),
            "{\"token\":\"Hello\",\"logprob\":0,"
            "\"bytes\":[72,101,108,108,111],\"top_logprobs\":[]}");
}

TEST_F(LogprobEncodeTest, IncompleteCharacterReportsTheDecoderSubstitute) {
  const loom_serve_text_logprob_t logprob = {
      .logprob = -0.5f,
      .count = 1,
      .top_tokens = {3},
      .top_logprobs = {-0.5f},
  };
  IREE_ASSERT_OK(loom_serve_text_logprob_encode(
      tokenizer_, 3, &logprob, 0, iree_allocator_system(), &output_));
  EXPECT_EQ(Output(),
            "{\"token\":\"\xEF\xBF\xBD\",\"logprob\":-0.5,"
            "\"bytes\":[239,191,189],\"top_logprobs\":[]}");
}

TEST_F(LogprobEncodeTest, LongTokenTextGrowsDecodeStorage) {
  const loom_serve_text_logprob_t logprob = {
      .logprob = -0.5f,
      .count = 1,
      .top_tokens = {4},
      .top_logprobs = {-0.5f},
  };
  IREE_ASSERT_OK(loom_serve_text_logprob_encode(
      tokenizer_, 4, &logprob, 0, iree_allocator_system(), &output_));
  std::string bytes;
  for (size_t i = 0; i < long_text_.size(); ++i) {
    bytes += i ? ",97" : "97";
  }
  EXPECT_EQ(Output(), "{\"token\":\"" + long_text_ +
                          "\",\"logprob\":-0.5,\"bytes\":[" + bytes +
                          "],\"top_logprobs\":[]}");
}

}  // namespace
