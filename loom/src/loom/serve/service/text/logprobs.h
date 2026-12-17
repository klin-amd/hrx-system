// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#ifndef LOOM_SERVE_SERVICE_TEXT_LOGPROBS_H_
#define LOOM_SERVE_SERVICE_TEXT_LOGPROBS_H_

#include "iree/base/api.h"
#include "iree/tokenizer/tokenizer.h"
#include "loom/serve/service/text/request.h"

#ifdef __cplusplus
extern "C" {
#endif

// Distribution summary of one selected token, independent of the request that
// selected it. Values are natural-log probabilities of the unmodified source
// distribution; sampling options do not change them.
typedef struct loom_serve_text_logprob_t {
  // Log probability of the selected token; valid only when count is non-zero.
  float logprob;
  // Valid alternatives. Zero denotes that no distribution was published.
  uint32_t count;
  // Most likely tokens by descending probability; equal values order by ID.
  int32_t top_tokens[LOOM_SERVE_TEXT_TOP_LOGPROBS_CAPACITY];
  // Log probabilities parallel to top_tokens.
  float top_logprobs[LOOM_SERVE_TEXT_TOP_LOGPROBS_CAPACITY];
} loom_serve_text_logprob_t;

// Summarizes one row of little-endian f32 logits indexed by token ID. The row
// needs no alignment. Non-finite logits take no part in the distribution; a
// selected token outside the row or with a non-finite logit publishes none.
void loom_serve_text_logprob_compute(iree_const_byte_span_t logits,
                                     int32_t token,
                                     loom_serve_text_logprob_t* out_logprob);

// Appends one OpenAI chat logprobs content item without a separator. Token
// text decodes each ID alone, so a token holding part of a character reports
// what the tokenizer's decoder substitutes for it; bytes is the UTF-8 encoding
// of that text. top_count is clamped to the published alternatives. logprob
// has a non-zero count; allocator backs transient decode storage.
iree_status_t loom_serve_text_logprob_encode(
    const iree_tokenizer_t* tokenizer, int32_t token,
    const loom_serve_text_logprob_t* logprob, uint32_t top_count,
    iree_allocator_t allocator, iree_string_builder_t* output);

#ifdef __cplusplus
}  // extern "C"
#endif

#endif  // LOOM_SERVE_SERVICE_TEXT_LOGPROBS_H_
