// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "loom/serve/service/text/logprobs.h"

#include <math.h>
#include <string.h>

#include "loom/util/json.h"
#include "loom/util/stream.h"

enum {
  // Covers ordinary vocabulary entries without transient heap storage.
  LOOM_SERVE_TEXT_LOGPROB_INLINE_TEXT_CAPACITY = 64,
  // Bounds retries for one token whose text exceeds the inline storage.
  LOOM_SERVE_TEXT_LOGPROB_MAX_TEXT_CAPACITY = 64 * 1024,
};

void loom_serve_text_logprob_compute(iree_const_byte_span_t logits,
                                     int32_t token,
                                     loom_serve_text_logprob_t* out_logprob) {
  memset(out_logprob, 0, sizeof(*out_logprob));
  const iree_host_size_t count = logits.data_length / sizeof(float);
  if (token < 0 || (iree_host_size_t)token >= count) {
    return;
  }
  const float selected = iree_unaligned_load_le_f32(
      logits.data + (iree_host_size_t)token * sizeof(float));
  if (!isfinite(selected)) {
    return;
  }

  float maximum = selected;
  for (iree_host_size_t i = 0; i < count; ++i) {
    const float value =
        iree_unaligned_load_le_f32(logits.data + i * sizeof(float));
    if (isfinite(value) && value > maximum) {
      maximum = value;
    }
  }

  // Alternatives hold logits until the normalizer is known. Ascending IDs and
  // a strict comparison leave equal logits ordered by ID.
  uint32_t top_count = 0;
  double sum = 0.0;
  for (iree_host_size_t i = 0; i < count; ++i) {
    const float value =
        iree_unaligned_load_le_f32(logits.data + i * sizeof(float));
    if (!isfinite(value)) {
      continue;
    }
    sum += exp((double)value - (double)maximum);
    if (top_count == LOOM_SERVE_TEXT_TOP_LOGPROBS_CAPACITY &&
        value <= out_logprob->top_logprobs[top_count - 1]) {
      continue;
    }
    uint32_t position = top_count < LOOM_SERVE_TEXT_TOP_LOGPROBS_CAPACITY
                            ? top_count++
                            : top_count - 1;
    for (; position && value > out_logprob->top_logprobs[position - 1];
         --position) {
      out_logprob->top_tokens[position] = out_logprob->top_tokens[position - 1];
      out_logprob->top_logprobs[position] =
          out_logprob->top_logprobs[position - 1];
    }
    out_logprob->top_tokens[position] = (int32_t)i;
    out_logprob->top_logprobs[position] = value;
  }

  const double normalizer = (double)maximum + log(sum);
  out_logprob->logprob = (float)((double)selected - normalizer);
  for (uint32_t i = 0; i < top_count; ++i) {
    out_logprob->top_logprobs[i] =
        (float)((double)out_logprob->top_logprobs[i] - normalizer);
  }
  out_logprob->count = top_count;
}

// Appends the members shared by an item and its alternatives, leaving the
// object open.
static iree_status_t loom_serve_text_logprob_encode_token(
    const iree_tokenizer_t* tokenizer, int32_t token, float logprob,
    iree_allocator_t allocator, iree_string_builder_t* output) {
  char inline_text[LOOM_SERVE_TEXT_LOGPROB_INLINE_TEXT_CAPACITY];
  char* text = inline_text;
  iree_host_size_t capacity = sizeof(inline_text);
  void* storage = NULL;
  iree_host_size_t length = 0;
  const iree_tokenizer_token_id_list_t tokens =
      iree_tokenizer_make_token_id_list(&token, 1);
  iree_status_t status = iree_tokenizer_decode(
      tokenizer, tokens, IREE_TOKENIZER_DECODE_FLAG_NONE,
      iree_make_mutable_string_view(text, capacity), allocator, &length);
  while (iree_status_is_resource_exhausted(status) &&
         capacity < LOOM_SERVE_TEXT_LOGPROB_MAX_TEXT_CAPACITY) {
    iree_status_ignore(status);
    capacity *= 4;
    status = iree_allocator_realloc(allocator, capacity, &storage);
    if (!iree_status_is_ok(status)) {
      break;
    }
    text = (char*)storage;
    status = iree_tokenizer_decode(
        tokenizer, tokens, IREE_TOKENIZER_DECODE_FLAG_NONE,
        iree_make_mutable_string_view(text, capacity), allocator, &length);
  }
  if (iree_status_is_ok(status)) {
    status = iree_string_builder_append_cstring(output, "{\"token\":");
  }
  if (iree_status_is_ok(status)) {
    loom_output_stream_t stream;
    loom_output_stream_for_builder(output, &stream);
    status = loom_json_write_escaped_string(
        &stream, iree_make_string_view(text, length));
  }
  if (iree_status_is_ok(status)) {
    status = iree_string_builder_append_format(
        output, ",\"logprob\":%.9g,\"bytes\":[", (double)logprob);
  }
  for (iree_host_size_t i = 0; i < length && iree_status_is_ok(status); ++i) {
    status = iree_string_builder_append_format(output, i ? ",%u" : "%u",
                                               (unsigned)(uint8_t)text[i]);
  }
  if (iree_status_is_ok(status)) {
    status = iree_string_builder_append_cstring(output, "]");
  }
  iree_allocator_free(allocator, storage);
  return status;
}

iree_status_t loom_serve_text_logprob_encode(
    const iree_tokenizer_t* tokenizer, int32_t token,
    const loom_serve_text_logprob_t* logprob, uint32_t top_count,
    iree_allocator_t allocator, iree_string_builder_t* output) {
  IREE_RETURN_IF_ERROR(loom_serve_text_logprob_encode_token(
      tokenizer, token, logprob->logprob, allocator, output));
  IREE_RETURN_IF_ERROR(
      iree_string_builder_append_cstring(output, ",\"top_logprobs\":["));
  top_count = iree_min(top_count, logprob->count);
  for (uint32_t i = 0; i < top_count; ++i) {
    if (i) {
      IREE_RETURN_IF_ERROR(iree_string_builder_append_cstring(output, ","));
    }
    IREE_RETURN_IF_ERROR(loom_serve_text_logprob_encode_token(
        tokenizer, logprob->top_tokens[i], logprob->top_logprobs[i], allocator,
        output));
    IREE_RETURN_IF_ERROR(iree_string_builder_append_cstring(output, "}"));
  }
  return iree_string_builder_append_cstring(output, "]}");
}
