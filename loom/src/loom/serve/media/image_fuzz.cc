// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "iree/base/internal/base64.h"
#include "loom/serve/media/image.h"
#include "loom/serve/media/image_codec.h"
#include "loom/serve/media/image_request.h"

static const loom_serve_media_image_limits_t kLimits = {
    .compressed_bytes = 65536,
    .width = 128,
    .height = 128,
    .pixels = 16384,
};

// Decodes two inspected inputs in one cohort, then carries them to the
// source-packet boundary.
static iree_status_t Realize(const loom_serve_media_image_input_t* first,
                             const loom_serve_media_image_input_t* second) {
  const loom_serve_media_image_input_t* images[] = {first, second};
  const size_t first_size = first->info.pixel_length;
  const size_t second_size = second->info.pixel_length;
  std::vector<uint8_t> pixels(first_size + second_size);
  const iree_byte_span_t destinations[] = {
      iree_make_byte_span(pixels.data(), first_size),
      iree_make_byte_span(pixels.data() + first_size, second_size)};
  iree_status_t results[2];
  iree_status_t status = loom_serve_media_image_decode_batch(
      2, images, destinations, iree_allocator_system(), results);
  for (auto result : results) {
    iree_status_free(result);
  }
  if (iree_status_is_ok(status)) {
    // The inspected inputs reach the source-packet boundary with distinct
    // metadata alignment and projection extents in one cohort.
    const uint8_t metadata[] = {1, 2, 3};
    const loom_serve_media_image_request_t requests[] = {
        {1, first, {}, 1},
        {1, second, iree_make_const_byte_span(metadata, sizeof(metadata)), 3},
    };
    iree_vm_buffer_t* packets[2];
    status = loom_serve_media_image_request_create_batch(
        2, requests, iree_allocator_system(), packets, results);
    for (size_t i = 0; i < 2; ++i) {
      iree_vm_buffer_release(packets[i]);
      iree_status_free(results[i]);
    }
  }
  return status;
}

static void ExerciseImage(iree_string_view_t input) {
  loom_serve_media_image_input_t image;
  iree_status_t status = loom_serve_media_image_input_initialize(
      loom_serve_media_image_source_from_data_url(input), &kLimits,
      iree_allocator_system(), &image);
  if (iree_status_is_ok(status)) {
    status = Realize(&image, &image);
  }
  loom_serve_media_image_input_deinitialize(&image);
  // Malformed input is the expected result of mutation at this API boundary.
  iree_status_free(status);
}

// A container is one base64 payload holding many frames: the first frame owns
// the compressed bytes and the last one borrows them, so one pass decodes the
// whole stream.
static void ExerciseVideo(loom_serve_media_image_format_t format,
                          iree_string_view_t encoded) {
  const loom_serve_media_image_source_t source = {
      .value = encoded,
      .format = format,
  };
  loom_serve_media_video_info_t video;
  iree_status_t status = loom_serve_media_video_inspect(
      source, &kLimits, iree_allocator_system(), &video);
  loom_serve_media_image_input_t first = {};
  if (iree_status_is_ok(status)) {
    status = loom_serve_media_image_input_initialize(
        source, &kLimits, iree_allocator_system(), &first);
  }
  loom_serve_media_image_info_t last_info;
  if (iree_status_is_ok(status)) {
    status = loom_serve_media_video_frame_info(&video, video.frame_count - 1,
                                               &last_info);
  }
  if (iree_status_is_ok(status)) {
    loom_serve_media_image_input_t last;
    loom_serve_media_image_input_borrow(&first, &last_info, &last);
    status = Realize(&first, &last);
  }
  loom_serve_media_image_input_deinitialize(&first);
  // Malformed input is the expected result of mutation at this API boundary.
  iree_status_free(status);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size > 65536) {
    return 0;
  }
  // Text corpus entries end in a line separator outside the data URL.
  if (size && data[size - 1] == '\n') {
    --size;
  }
  // A container never arrives as an image data URL; the request parser strips
  // the header of a video URL and names the format.
  iree_string_view_t text =
      iree_make_string_view(reinterpret_cast<const char*>(data), size);
  if (iree_string_view_consume_prefix(&text,
                                      IREE_SV("data:video/mp4;base64,"))) {
    ExerciseVideo(LOOM_SERVE_MEDIA_IMAGE_FORMAT_MP4, text);
  } else {
    ExerciseImage(text);
  }
  const loom_serve_media_image_codec_t* const* codecs = nullptr;
  const iree_host_size_t count = loom_serve_media_image_codecs(&codecs);
  if (!size || !count) {
    return 0;
  }
  const auto* codec = codecs[data[0] % count];
  std::string encoded(iree_base64_encoded_size(size - 1), '\0');
  iree_host_size_t written = 0;
  iree_status_t status = iree_base64_encode(
      iree_make_const_byte_span(data + 1, size - 1),
      iree_make_mutable_string_view(encoded.data(), encoded.size()), &written);
  if (iree_status_is_ok(status) &&
      codec->format == LOOM_SERVE_MEDIA_IMAGE_FORMAT_MP4) {
    encoded.resize(written);
    ExerciseVideo(codec->format,
                  iree_make_string_view(encoded.data(), encoded.size()));
  } else if (iree_status_is_ok(status)) {
    encoded.resize(written);
    const std::string url =
        "data:" + std::string(codec->mime_type.data, codec->mime_type.size) +
        ";base64," + encoded;
    ExerciseImage(iree_make_string_view(url.data(), url.size()));
  }
  iree_status_free(status);
  return 0;
}
