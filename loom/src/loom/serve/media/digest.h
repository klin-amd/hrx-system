// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#ifndef LOOM_SERVE_MEDIA_DIGEST_H_
#define LOOM_SERVE_MEDIA_DIGEST_H_

#include "loom/util/digest.h"

// Media cache identities use the shared SHA-256 representation.
typedef loom_sha256_t loom_serve_media_digest_t;

static inline void loom_serve_media_digest_compute(
    iree_const_byte_span_t data, loom_serve_media_digest_t* out_digest) {
  loom_sha256_compute(data, out_digest);
}

// Derives the identity of one member of a multi-part payload from the payload
// digest and the member ordinal.
static inline void loom_serve_media_digest_derive(
    const loom_serve_media_digest_t* payload, uint32_t ordinal,
    loom_serve_media_digest_t* out_digest) {
  const uint8_t ordinal_bytes[4] = {
      (uint8_t)ordinal,
      (uint8_t)(ordinal >> 8),
      (uint8_t)(ordinal >> 16),
      (uint8_t)(ordinal >> 24),
  };
  loom_sha256_state_t state;
  loom_sha256_initialize(&state);
  loom_sha256_update(&state, iree_make_const_byte_span(payload->bytes,
                                                       sizeof(payload->bytes)));
  loom_sha256_update(&state, iree_make_const_byte_span(ordinal_bytes,
                                                       sizeof(ordinal_bytes)));
  loom_sha256_finalize(&state, out_digest);
}

static inline bool loom_serve_media_digest_equal(
    const loom_serve_media_digest_t* lhs,
    const loom_serve_media_digest_t* rhs) {
  return loom_sha256_equal(lhs, rhs);
}

#endif  // LOOM_SERVE_MEDIA_DIGEST_H_
