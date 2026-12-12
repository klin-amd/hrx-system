// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// MP4 container provider. One image is one display-order frame of the first
// video track, which must hold progressive 8-bit 4:2:0 H.264 (avc1).
//
// The demuxer accepts the layout common muxers write for a short clip with a
// constant frame rate, and rejects every payload whose presentation it would
// not reproduce: fragmented files, variable frame rates, edit lists that trim,
// shift, or retime the track, transformed tracks, and negative composition
// offsets. Frames are numbered in decoder output order, one per sample.
//
// Pixels match FFmpeg's default unscaled yuv420p to packed RGB conversion on
// x86-64: BT.601 limited-range coefficients whatever the stream declares, and
// each chroma sample replicated over its 2x2 luma block.

#include <errno.h>
#include <string.h>

#include "edge264.h"
#include "loom/serve/media/image_codec.h"
#include "loom/serve/media/image_metadata.h"

static uint64_t loom_serve_media_mp4_load_be_u64(const uint8_t* data) {
  return ((uint64_t)loom_serve_media_load_be_u32(data) << 32) |
         (uint64_t)loom_serve_media_load_be_u32(data + 4);
}

// Consumes the next box of |container| and returns its type and body.
static iree_status_t loom_serve_media_mp4_next_box(
    iree_const_byte_span_t* container, const uint8_t** out_type,
    iree_const_byte_span_t* out_body) {
  if (container->data_length < 8) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "truncated MP4 box header");
  }
  uint64_t length = loom_serve_media_load_be_u32(container->data);
  iree_host_size_t header_length = 8;
  if (length == 1) {
    if (container->data_length < 16) {
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "truncated MP4 box header");
    }
    length = loom_serve_media_mp4_load_be_u64(container->data + 8);
    header_length = 16;
  } else if (length == 0) {
    length = container->data_length;
  }
  if (length < header_length || length > container->data_length) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 box exceeds its container");
  }
  *out_type = container->data + 4;
  *out_body =
      iree_make_const_byte_span(container->data + header_length,
                                (iree_host_size_t)length - header_length);
  container->data += (iree_host_size_t)length;
  container->data_length -= (iree_host_size_t)length;
  return iree_ok_status();
}

// Finds the first |type| box directly inside |container|. |out_body| has NULL
// data when there is none.
static iree_status_t loom_serve_media_mp4_find_box(
    iree_const_byte_span_t container, const char* type,
    iree_const_byte_span_t* out_body) {
  *out_body = iree_const_byte_span_empty();
  while (container.data_length) {
    const uint8_t* box_type = NULL;
    iree_const_byte_span_t body = iree_const_byte_span_empty();
    IREE_RETURN_IF_ERROR(
        loom_serve_media_mp4_next_box(&container, &box_type, &body));
    if (memcmp(box_type, type, 4) == 0) {
      *out_body = body;
      break;
    }
  }
  return iree_ok_status();
}

static iree_status_t loom_serve_media_mp4_require_box(
    iree_const_byte_span_t container, const char* type,
    iree_const_byte_span_t* out_body) {
  IREE_RETURN_IF_ERROR(
      loom_serve_media_mp4_find_box(container, type, out_body));
  if (!out_body->data) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 video has no %s box", type);
  }
  return iree_ok_status();
}

// Reads the entry count that ends a |header_length| byte table header and
// bounds the fixed-size entries following it.
static iree_status_t loom_serve_media_mp4_table(
    iree_const_byte_span_t body, iree_host_size_t header_length,
    iree_host_size_t entry_length, const char* type, uint32_t* out_count,
    const uint8_t** out_entries) {
  if (body.data_length < header_length) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "truncated MP4 %s box", type);
  }
  const uint32_t count =
      loom_serve_media_load_be_u32(body.data + header_length - 4);
  if (count > (body.data_length - header_length) / entry_length) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "truncated MP4 %s table", type);
  }
  *out_count = count;
  *out_entries = body.data + header_length;
  return iree_ok_status();
}

// Reads the timescale of an mvhd or mdhd box.
static iree_status_t loom_serve_media_mp4_timescale(
    iree_const_byte_span_t body, const char* type, uint32_t* out_timescale) {
  const iree_host_size_t offset =
      body.data_length && body.data[0] == 1 ? 20 : 12;
  if (body.data_length < offset + 4) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "truncated MP4 %s box", type);
  }
  *out_timescale = loom_serve_media_load_be_u32(body.data + offset);
  if (!*out_timescale) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 %s box has a zero timescale", type);
  }
  return iree_ok_status();
}

// Sample tables of the video track, borrowed from the compressed payload.
typedef struct loom_serve_media_mp4_track_t {
  // Picture width declared by the sample entry.
  uint32_t width;
  // Picture height declared by the sample entry.
  uint32_t height;
  // Number of samples; each sample is the access unit of one frame.
  uint32_t sample_count;
  // Constant frame rate in frames per second.
  double frame_rate;
  // Bytes of the big-endian length before every NAL unit of a sample.
  uint32_t nal_length_size;
  // Largest sample or parameter set in bytes, bounding every NAL unit.
  iree_host_size_t maximum_unit_length;
  // avcC parameter-set records, beginning at the SPS count.
  iree_const_byte_span_t parameter_sets;
  // stsz entries: one u32 size per sample.
  const uint8_t* sample_sizes;
  // stsc entries: first chunk, samples per chunk, description index.
  const uint8_t* chunk_runs;
  // Number of stsc entries; at least one.
  uint32_t chunk_run_count;
  // stco (u32) or co64 (u64) entries: one payload offset per chunk.
  const uint8_t* chunk_offsets;
  // Number of chunk offsets.
  uint32_t chunk_count;
  // Whether chunk_offsets holds co64 entries.
  bool wide_chunk_offsets;
} loom_serve_media_mp4_track_t;

// Position of the next sample in decode order.
typedef struct loom_serve_media_mp4_cursor_t {
  // Zero-based index of the next sample.
  uint32_t sample;
  // Zero-based chunk holding the next sample.
  uint32_t chunk;
  // stsc entry describing that chunk.
  uint32_t run;
  // Samples left in the open chunk; zero before a chunk is opened.
  uint32_t chunk_remaining;
  // Payload offset of the next sample.
  uint64_t offset;
} loom_serve_media_mp4_cursor_t;

static iree_status_t loom_serve_media_mp4_next_sample(
    const loom_serve_media_mp4_track_t* track, iree_const_byte_span_t data,
    loom_serve_media_mp4_cursor_t* cursor, iree_const_byte_span_t* out_sample) {
  if (!cursor->chunk_remaining) {
    if (cursor->chunk >= track->chunk_count) {
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "MP4 chunks hold fewer samples than stsz lists");
    }
    while (cursor->run + 1 < track->chunk_run_count &&
           loom_serve_media_load_be_u32(
               track->chunk_runs + (iree_host_size_t)(cursor->run + 1) * 12) <=
               cursor->chunk + 1) {
      ++cursor->run;
    }
    cursor->chunk_remaining = loom_serve_media_load_be_u32(
        track->chunk_runs + (iree_host_size_t)cursor->run * 12 + 4);
    cursor->offset =
        track->wide_chunk_offsets
            ? loom_serve_media_mp4_load_be_u64(
                  track->chunk_offsets + (iree_host_size_t)cursor->chunk * 8)
            : loom_serve_media_load_be_u32(track->chunk_offsets +
                                           (iree_host_size_t)cursor->chunk * 4);
  }
  const uint32_t length = loom_serve_media_load_be_u32(
      track->sample_sizes + (iree_host_size_t)cursor->sample * 4);
  if (!length || cursor->offset > data.data_length ||
      length > data.data_length - cursor->offset) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 sample %" PRIu32
                            " is empty or outside the payload",
                            cursor->sample);
  }
  *out_sample = iree_make_const_byte_span(
      data.data + (iree_host_size_t)cursor->offset, length);
  cursor->offset += length;
  ++cursor->sample;
  if (!--cursor->chunk_remaining) {
    ++cursor->chunk;
  }
  return iree_ok_status();
}

typedef iree_status_t (*loom_serve_media_mp4_unit_fn_t)(
    void* user_data, iree_const_byte_span_t unit);

// Visits the SPS records and then the PPS records of an avcC box.
static iree_status_t loom_serve_media_mp4_visit_parameter_sets(
    iree_const_byte_span_t sets, loom_serve_media_mp4_unit_fn_t visit,
    void* user_data) {
  iree_host_size_t offset = 0;
  for (uint32_t group = 0; group < 2; ++group) {
    if (offset >= sets.data_length) {
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "truncated MP4 avcC box");
    }
    const uint32_t count = sets.data[offset++] & (group ? 0xff : 0x1f);
    if (!count) {
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "MP4 avcC box has no %s", group ? "PPS" : "SPS");
    }
    for (uint32_t i = 0; i < count; ++i) {
      if (sets.data_length - offset < 2) {
        return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                                "truncated MP4 avcC box");
      }
      const uint32_t length = loom_serve_media_load_be_u16(sets.data + offset);
      offset += 2;
      if (!length || length > sets.data_length - offset) {
        return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                                "truncated MP4 avcC box");
      }
      if ((sets.data[offset] & 0x1f) != (group ? 8u : 7u)) {
        return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                                "MP4 avcC box holds a NAL unit that is not %s",
                                group ? "a PPS" : "an SPS");
      }
      IREE_RETURN_IF_ERROR(visit(
          user_data, iree_make_const_byte_span(sets.data + offset, length)));
      offset += length;
    }
  }
  return iree_ok_status();
}

static iree_status_t loom_serve_media_mp4_measure_unit(
    void* user_data, iree_const_byte_span_t unit) {
  iree_host_size_t* maximum_length = user_data;
  *maximum_length = iree_max(*maximum_length, unit.data_length);
  return iree_ok_status();
}

// Finds the first video track and the timescale of the movie holding it.
static iree_status_t loom_serve_media_mp4_find_video_track(
    iree_const_byte_span_t data, iree_const_byte_span_t* out_trak,
    iree_const_byte_span_t* out_mdia, uint32_t* out_movie_timescale) {
  if (data.data_length < 8 || memcmp(data.data + 4, "ftyp", 4) != 0) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "video/mp4 data has no MP4 signature");
  }
  iree_const_byte_span_t moov = iree_const_byte_span_empty();
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(data, "moov", &moov));
  iree_const_byte_span_t body = iree_const_byte_span_empty();
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(moov, "mvhd", &body));
  IREE_RETURN_IF_ERROR(
      loom_serve_media_mp4_timescale(body, "mvhd", out_movie_timescale));
  while (moov.data_length) {
    const uint8_t* type = NULL;
    iree_const_byte_span_t trak = iree_const_byte_span_empty();
    IREE_RETURN_IF_ERROR(loom_serve_media_mp4_next_box(&moov, &type, &trak));
    if (memcmp(type, "trak", 4) != 0) {
      continue;
    }
    IREE_RETURN_IF_ERROR(
        loom_serve_media_mp4_require_box(trak, "mdia", out_mdia));
    IREE_RETURN_IF_ERROR(
        loom_serve_media_mp4_require_box(*out_mdia, "hdlr", &body));
    if (body.data_length >= 12 && memcmp(body.data + 8, "vide", 4) == 0) {
      *out_trak = trak;
      return iree_ok_status();
    }
  }
  return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                          "MP4 payload has no video track");
}

// Rejects a track whose display matrix rotates, flips, scales, or moves it.
static iree_status_t loom_serve_media_mp4_check_matrix(
    iree_const_byte_span_t trak) {
  static const uint8_t identity[36] = {
      0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,    0, 0, 0, 1,
      0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x40, 0, 0, 0,
  };
  iree_const_byte_span_t body = iree_const_byte_span_empty();
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(trak, "tkhd", &body));
  const iree_host_size_t offset =
      body.data_length && body.data[0] == 1 ? 52 : 40;
  if (body.data_length < offset + sizeof(identity)) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "truncated MP4 tkhd box");
  }
  if (memcmp(body.data + offset, identity, sizeof(identity)) != 0) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "transformed MP4 video tracks are not supported");
  }
  return iree_ok_status();
}

static iree_status_t loom_serve_media_mp4_read_sample_entry(
    iree_const_byte_span_t stbl, loom_serve_media_mp4_track_t* track) {
  iree_const_byte_span_t body = iree_const_byte_span_empty();
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(stbl, "stsd", &body));
  if (body.data_length < 8 ||
      loom_serve_media_load_be_u32(body.data + 4) != 1) {
    return iree_make_status(
        IREE_STATUS_INVALID_ARGUMENT,
        "MP4 video track must have exactly one sample description");
  }
  iree_const_byte_span_t entries =
      iree_make_const_byte_span(body.data + 8, body.data_length - 8);
  const uint8_t* type = NULL;
  iree_const_byte_span_t entry = iree_const_byte_span_empty();
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_next_box(&entries, &type, &entry));
  if (memcmp(type, "avc1", 4) != 0) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 video track is not H.264 (avc1)");
  }
  if (entry.data_length < 78) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "truncated MP4 avc1 sample entry");
  }
  track->width = loom_serve_media_load_be_u16(entry.data + 24);
  track->height = loom_serve_media_load_be_u16(entry.data + 26);
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(
      iree_make_const_byte_span(entry.data + 78, entry.data_length - 78),
      "avcC", &body));
  if (body.data_length < 6 || body.data[0] != 1 || (body.data[4] & 3) == 2) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "invalid MP4 avcC box");
  }
  track->nal_length_size = (body.data[4] & 3u) + 1u;
  track->parameter_sets =
      iree_make_const_byte_span(body.data + 5, body.data_length - 5);
  return loom_serve_media_mp4_visit_parameter_sets(
      track->parameter_sets, loom_serve_media_mp4_measure_unit,
      &track->maximum_unit_length);
}

static iree_status_t loom_serve_media_mp4_read_sample_tables(
    iree_const_byte_span_t stbl, loom_serve_media_mp4_track_t* track) {
  iree_const_byte_span_t body = iree_const_byte_span_empty();
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(stbl, "stsz", &body));
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_table(
      body, 12, 4, "stsz", &track->sample_count, &track->sample_sizes));
  if (loom_serve_media_load_be_u32(body.data + 4) != 0) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 video samples of one shared size are not "
                            "supported");
  }
  if (!track->sample_count) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 video track lists no samples; fragmented "
                            "files are not supported");
  }

  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(stbl, "stsc", &body));
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_table(
      body, 8, 12, "stsc", &track->chunk_run_count, &track->chunk_runs));
  uint32_t previous_first_chunk = 0;
  for (uint32_t i = 0; i < track->chunk_run_count; ++i) {
    const uint8_t* run = track->chunk_runs + (iree_host_size_t)i * 12;
    const uint32_t first_chunk = loom_serve_media_load_be_u32(run);
    if ((i ? first_chunk <= previous_first_chunk : first_chunk != 1) ||
        !loom_serve_media_load_be_u32(run + 4) ||
        loom_serve_media_load_be_u32(run + 8) != 1) {
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "invalid MP4 stsc table");
    }
    previous_first_chunk = first_chunk;
  }
  if (!track->chunk_run_count) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "invalid MP4 stsc table");
  }

  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_find_box(stbl, "stco", &body));
  if (body.data) {
    return loom_serve_media_mp4_table(body, 8, 4, "stco", &track->chunk_count,
                                      &track->chunk_offsets);
  }
  track->wide_chunk_offsets = true;
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(stbl, "co64", &body));
  return loom_serve_media_mp4_table(body, 8, 8, "co64", &track->chunk_count,
                                    &track->chunk_offsets);
}

// Reads the frame rate and rejects every timeline in which the frames a
// player presents are not exactly the samples, one per constant interval.
static iree_status_t loom_serve_media_mp4_read_timing(
    iree_const_byte_span_t trak, iree_const_byte_span_t mdia,
    iree_const_byte_span_t stbl, uint32_t movie_timescale,
    loom_serve_media_mp4_track_t* track) {
  iree_const_byte_span_t body = iree_const_byte_span_empty();
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(mdia, "mdhd", &body));
  uint32_t timescale = 0;
  IREE_RETURN_IF_ERROR(
      loom_serve_media_mp4_timescale(body, "mdhd", &timescale));

  uint32_t count = 0;
  const uint8_t* entries = NULL;
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(stbl, "stts", &body));
  IREE_RETURN_IF_ERROR(
      loom_serve_media_mp4_table(body, 8, 8, "stts", &count, &entries));
  if (count != 1) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 video with a variable frame rate is not "
                            "supported");
  }
  const uint64_t delta = loom_serve_media_load_be_u32(entries + 4);
  if (loom_serve_media_load_be_u32(entries) != track->sample_count || !delta) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "invalid MP4 stts table");
  }
  track->frame_rate = (double)timescale / (double)delta;

  // Earliest and latest composition time over all samples.
  uint64_t first_time = 0;
  uint64_t last_time = (track->sample_count - 1) * delta;
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_find_box(stbl, "ctts", &body));
  if (body.data) {
    IREE_RETURN_IF_ERROR(
        loom_serve_media_mp4_table(body, 8, 8, "ctts", &count, &entries));
    first_time = UINT64_MAX;
    last_time = 0;
    uint32_t sample = 0;
    for (uint32_t i = 0; i < count && sample < track->sample_count; ++i) {
      const uint32_t run = iree_min(loom_serve_media_load_be_u32(entries),
                                    track->sample_count - sample);
      const uint32_t offset = loom_serve_media_load_be_u32(entries + 4);
      entries += 8;
      if (offset > INT32_MAX) {
        return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                                "MP4 video with negative composition offsets "
                                "is not supported");
      }
      if (!run) {
        continue;
      }
      first_time = iree_min(first_time, sample * delta + offset);
      last_time = iree_max(last_time, (sample + run - 1) * delta + offset);
      sample += run;
    }
    if (sample != track->sample_count) {
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "MP4 ctts table does not cover every sample");
    }
  }

  // An edit list may only do what muxers use it for: start the presentation at
  // the first composition time and run past the last one.
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_find_box(trak, "edts", &body));
  if (!body.data) {
    return iree_ok_status();
  }
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_find_box(body, "elst", &body));
  if (!body.data) {
    return iree_ok_status();
  }
  const bool wide = body.data_length && body.data[0] == 1;
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_table(body, 8, wide ? 20 : 12,
                                                  "elst", &count, &entries));
  if (!count) {
    return iree_ok_status();
  }
  const uint64_t duration = wide ? loom_serve_media_mp4_load_be_u64(entries)
                                 : loom_serve_media_load_be_u32(entries);
  const uint64_t media_time =
      wide ? loom_serve_media_mp4_load_be_u64(entries + 8)
           : loom_serve_media_load_be_u32(entries + 4);
  const uint32_t rate = loom_serve_media_load_be_u32(entries + (wide ? 16 : 8));
  if (count != 1 || rate != 0x00010000u || media_time != first_time ||
      duration > UINT32_MAX ||
      (duration * timescale + movie_timescale / 2) / movie_timescale <=
          last_time - first_time) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 edit lists that trim, shift, or retime the "
                            "video track are not supported");
  }
  return iree_ok_status();
}

// Reads and validates everything decode needs. Every sample is checked to lie
// inside |data|, so decode walks the tables without further table checks.
static iree_status_t loom_serve_media_mp4_track_read(
    iree_const_byte_span_t data, loom_serve_media_mp4_track_t* out_track) {
  memset(out_track, 0, sizeof(*out_track));
  iree_const_byte_span_t trak = iree_const_byte_span_empty();
  iree_const_byte_span_t mdia = iree_const_byte_span_empty();
  uint32_t movie_timescale = 0;
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_find_video_track(
      data, &trak, &mdia, &movie_timescale));
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_check_matrix(trak));
  iree_const_byte_span_t minf = iree_const_byte_span_empty();
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(mdia, "minf", &minf));
  iree_const_byte_span_t stbl = iree_const_byte_span_empty();
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_require_box(minf, "stbl", &stbl));
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_read_sample_entry(stbl, out_track));
  IREE_RETURN_IF_ERROR(
      loom_serve_media_mp4_read_sample_tables(stbl, out_track));
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_read_timing(
      trak, mdia, stbl, movie_timescale, out_track));

  // Samples may not share bytes, which bounds decode work by the payload.
  loom_serve_media_mp4_cursor_t cursor = {0};
  uint64_t total_length = 0;
  while (cursor.sample < out_track->sample_count) {
    iree_const_byte_span_t sample = iree_const_byte_span_empty();
    IREE_RETURN_IF_ERROR(
        loom_serve_media_mp4_next_sample(out_track, data, &cursor, &sample));
    total_length += sample.data_length;
    out_track->maximum_unit_length =
        iree_max(out_track->maximum_unit_length, sample.data_length);
  }
  if (total_length > data.data_length) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "MP4 samples overlap");
  }
  return iree_ok_status();
}

// One payload being decoded for every batch item that is a frame of it.
typedef struct loom_serve_media_mp4_decoder_t {
  // H.264 decoder; NULL until opened.
  Edge264Decoder* decoder;
  // Validated tables of the payload.
  const loom_serve_media_mp4_track_t* track;
  // Compressed payload identifying the batch items to fill.
  iree_const_byte_span_t data;
  // Whole batch; only items borrowing |data| take part.
  loom_serve_media_image_decoding_t* images;
  // Number of batch items.
  iree_host_size_t count;
  // 16-byte aligned copy of the NAL unit being decoded, with its padding.
  uint8_t* scratch;
  // Largest picture sample storage the declared geometry can require.
  iree_host_size_t maximum_samples_length;
  // Largest macroblock storage the declared geometry can require.
  iree_host_size_t maximum_macroblocks_length;
  // Frame buffers the decoder currently holds.
  iree_host_size_t live_frames;
  // Display-order index of the next frame the decoder releases.
  uint32_t next_frame;
  // Last display-order frame any item requests.
  uint32_t last_frame;
} loom_serve_media_mp4_decoder_t;

static bool loom_serve_media_mp4_same_payload(iree_const_byte_span_t lhs,
                                              iree_const_byte_span_t rhs) {
  return lhs.data == rhs.data && lhs.data_length == rhs.data_length;
}

// Provides one frame buffer. A stream may neither claim more storage per frame
// than the geometry admitted at inspection requires, nor hold more than a fixed
// total, so a hostile parameter set cannot size the allocation.
static void loom_serve_media_mp4_allocate_frame(
    void** samples, unsigned samples_length, void** macroblocks,
    unsigned macroblocks_length, int errno_on_fail, void* alloc_ctx) {
  (void)errno_on_fail;
  loom_serve_media_mp4_decoder_t* state = alloc_ctx;
  *samples = NULL;
  *macroblocks = NULL;
  const iree_host_size_t frame_budget = (iree_host_size_t)256 << 20;
  const iree_host_size_t macroblocks_offset =
      iree_host_align(samples_length, 16);
  const iree_host_size_t frame_length = macroblocks_offset + macroblocks_length;
  if (!frame_length || samples_length > state->maximum_samples_length ||
      macroblocks_length > state->maximum_macroblocks_length ||
      state->live_frames >= frame_budget / frame_length) {
    return;
  }
  void* allocation = NULL;
  iree_status_t status = iree_allocator_malloc_aligned(
      iree_allocator_system(), frame_length, 16, 0, &allocation);
  if (!iree_status_is_ok(status)) {
    iree_status_ignore(status);
    return;
  }
  *samples = allocation;
  *macroblocks = (uint8_t*)allocation + macroblocks_offset;
  ++state->live_frames;
}

static void loom_serve_media_mp4_free_frame(void* samples, void* macroblocks,
                                            void* alloc_ctx) {
  (void)macroblocks;
  loom_serve_media_mp4_decoder_t* state = alloc_ctx;
  if (!samples) {
    return;
  }
  iree_allocator_free_aligned(iree_allocator_system(), samples);
  --state->live_frames;
}

static iree_status_t loom_serve_media_mp4_decoder_status(int result) {
  switch (result) {
    case 0:
      return iree_ok_status();
    case ENOTSUP:
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "H.264 stream uses a coding tool that is not "
                              "supported");
    case ENOMEM:
      return iree_make_status(IREE_STATUS_RESOURCE_EXHAUSTED,
                              "H.264 stream needs more frame storage than its "
                              "declared geometry allows");
    default:
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "invalid H.264 stream");
  }
}

// Floor of |value| * |coefficient| / 65536. The reference conversion keeps the
// high half of a signed 16-bit product, which rounds toward negative infinity.
static inline int32_t loom_serve_media_mp4_scale(int32_t value,
                                                 int32_t coefficient) {
  const int32_t product = value * coefficient;
  return product >= 0 ? product >> 16 : -((65535 - product) >> 16);
}

static inline uint8_t loom_serve_media_mp4_clamp(int32_t value) {
  return (uint8_t)iree_min(iree_max(value, 0), 255);
}

static void loom_serve_media_mp4_convert(const Edge264Frame* frame,
                                         uint32_t width, uint32_t height,
                                         uint8_t* pixels) {
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* luma =
        frame->samples[0] + (iree_host_size_t)y * frame->stride_Y;
    // Both chroma planes share rows of stride_C bytes.
    const uint8_t* blue =
        frame->samples[1] + (iree_host_size_t)(y >> 1) * frame->stride_C;
    const uint8_t* red =
        frame->samples[2] + (iree_host_size_t)(y >> 1) * frame->stride_C;
    for (uint32_t x = 0; x < width; ++x) {
      const int32_t yy = loom_serve_media_mp4_scale(luma[x] * 8 - 128, 9539);
      const int32_t uu = blue[x >> 1] * 8 - 1024;
      const int32_t vv = red[x >> 1] * 8 - 1024;
      const int32_t red_offset = loom_serve_media_mp4_scale(vv, 13075);
      const int32_t green_offset = loom_serve_media_mp4_scale(uu, -3209) +
                                   loom_serve_media_mp4_scale(vv, -6660);
      const int32_t blue_offset = loom_serve_media_mp4_scale(uu, 16525);
      pixels[0] = loom_serve_media_mp4_clamp(yy + red_offset);
      pixels[1] = loom_serve_media_mp4_clamp(yy + green_offset);
      pixels[2] = loom_serve_media_mp4_clamp(yy + blue_offset);
      pixels += 3;
    }
  }
}

// Converts the next display-order frame into every item requesting it.
static iree_status_t loom_serve_media_mp4_emit_frame(
    loom_serve_media_mp4_decoder_t* state, const Edge264Frame* frame) {
  const loom_serve_media_mp4_track_t* track = state->track;
  if (!frame->samples[0] || frame->bit_depth_Y != 8 ||
      frame->bit_depth_C != 8 || (uint32_t)frame->width_Y != track->width ||
      (uint32_t)frame->height_Y != track->height ||
      frame->width_C * 2 != frame->width_Y ||
      frame->height_C * 2 != frame->height_Y) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "H.264 stream does not hold 8-bit 4:2:0 pictures "
                            "of the %" PRIu32 "x%" PRIu32
                            " geometry its container declares",
                            track->width, track->height);
  }
  if (frame->mb_errors) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "H.264 frame %" PRIu32 " is damaged",
                            state->next_frame);
  }
  for (iree_host_size_t i = 0; i < state->count; ++i) {
    if (loom_serve_media_mp4_same_payload(state->images[i].data, state->data) &&
        state->images[i].info->frame == state->next_frame) {
      loom_serve_media_mp4_convert(frame, track->width, track->height,
                                   state->images[i].pixels.data);
    }
  }
  ++state->next_frame;
  return iree_ok_status();
}

// Emits the frames the decoder has released, up to the last requested one.
static iree_status_t loom_serve_media_mp4_drain(
    loom_serve_media_mp4_decoder_t* state) {
  Edge264Frame frame = {0};
  while (state->next_frame <= state->last_frame &&
         !edge264_get_frame(state->decoder, &frame, 0)) {
    IREE_RETURN_IF_ERROR(loom_serve_media_mp4_emit_frame(state, &frame));
  }
  return iree_ok_status();
}

// Decodes one NAL unit and emits every frame that releases.
static iree_status_t loom_serve_media_mp4_decode_unit(
    void* user_data, iree_const_byte_span_t unit) {
  loom_serve_media_mp4_decoder_t* state = user_data;
  const uint32_t type = unit.data[0] & 0x1f;
  if (type >= 2 && type <= 4) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "H.264 data partitioning is not supported");
  }
  // Only slices and parameter sets contribute to the pictures.
  if (type != 1 && type != 5 && type != 7 && type != 8) {
    return iree_ok_status();
  }
  // The decoder reads whole 16-byte blocks around a unit and takes the two
  // bytes before it as part of its start code, so a unit is never decoded in
  // place: the copy follows a start code and precedes zeroed padding.
  uint8_t* buffer = state->scratch + 16;
  memcpy(buffer, unit.data, unit.data_length);
  memset(buffer + unit.data_length, 0, 32);
  while (true) {
    const int result = edge264_decode_NAL(
        state->decoder, buffer, buffer + unit.data_length, NULL, NULL);
    const uint32_t released_frame = state->next_frame;
    IREE_RETURN_IF_ERROR(loom_serve_media_mp4_drain(state));
    if (state->next_frame > state->last_frame) {
      return iree_ok_status();
    }
    if (result != ENOBUFS) {
      return loom_serve_media_mp4_decoder_status(result);
    }
    // The decoder asks for frames to be fetched before it retries the unit.
    if (state->next_frame == released_frame) {
      return iree_make_status(IREE_STATUS_RESOURCE_EXHAUSTED,
                              "H.264 stream needs more frame storage than its "
                              "declared geometry allows");
    }
  }
}

static iree_status_t loom_serve_media_mp4_decode_sample(
    loom_serve_media_mp4_decoder_t* state, iree_const_byte_span_t sample) {
  const uint32_t length_size = state->track->nal_length_size;
  iree_host_size_t offset = 0;
  while (offset < sample.data_length &&
         state->next_frame <= state->last_frame) {
    if (sample.data_length - offset < length_size) {
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "truncated H.264 NAL unit length");
    }
    uint32_t length = 0;
    for (uint32_t i = 0; i < length_size; ++i) {
      length = (length << 8) | sample.data[offset++];
    }
    if (!length || length > sample.data_length - offset) {
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "H.264 NAL unit exceeds its MP4 sample");
    }
    IREE_RETURN_IF_ERROR(loom_serve_media_mp4_decode_unit(
        state, iree_make_const_byte_span(sample.data + offset, length)));
    offset += length;
  }
  return iree_ok_status();
}

// Ends the stream so the decoder releases the frames it still reorders.
static iree_status_t loom_serve_media_mp4_flush(
    loom_serve_media_mp4_decoder_t* state) {
  uint8_t* buffer = state->scratch + 16;
  while (state->next_frame <= state->last_frame) {
    const int result =
        edge264_decode_NAL(state->decoder, buffer, buffer, NULL, NULL);
    const uint32_t released_frame = state->next_frame;
    IREE_RETURN_IF_ERROR(loom_serve_media_mp4_drain(state));
    if (result == ENODATA || state->next_frame == released_frame) {
      break;
    }
  }
  if (state->next_frame <= state->last_frame) {
    return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                            "H.264 stream ends before frame %" PRIu32,
                            state->last_frame);
  }
  return iree_ok_status();
}

// Decodes the payload of item |first| once, for every item that is one of its
// frames. A failure applies to all of them.
static iree_status_t loom_serve_media_mp4_decode_payload(
    iree_host_size_t first, iree_host_size_t count,
    loom_serve_media_image_decoding_t* images) {
  const iree_const_byte_span_t data = images[first].data;
  loom_serve_media_mp4_track_t track;
  IREE_RETURN_IF_ERROR(loom_serve_media_mp4_track_read(data, &track));
  loom_serve_media_mp4_decoder_t state = {
      .track = &track,
      .data = data,
      .images = images,
      .count = count,
  };
  const uint64_t pixel_length = (uint64_t)track.width * track.height * 3;
  for (iree_host_size_t i = first; i < count; ++i) {
    if (!loom_serve_media_mp4_same_payload(images[i].data, data)) {
      continue;
    }
    if (images[i].info->frame >= track.sample_count ||
        images[i].pixels.data_length != pixel_length) {
      return iree_make_status(IREE_STATUS_INVALID_ARGUMENT,
                              "MP4 geometry changed after inspection");
    }
    state.last_frame = iree_max(state.last_frame, images[i].info->frame);
  }

  // Sample planes are padded to whole macroblocks plus the decoder's stride
  // slack; macroblock state is bounded per macroblock with room to spare.
  const iree_host_size_t padded_width =
      iree_host_align(track.width, 16) + 16;
  const iree_host_size_t padded_height = iree_host_align(track.height, 16);
  state.maximum_samples_length =
      padded_width * padded_height + padded_width * (padded_height / 2) + 16;
  state.maximum_macroblocks_length =
      512 * (padded_width / 16) * (padded_height / 16);

  // 13 zero bytes and a start code, the unit, then 32 bytes of padding. The
  // allocation is zeroed, so only the last start-code byte is written.
  IREE_RETURN_IF_ERROR(iree_allocator_malloc_aligned(
      iree_allocator_system(), 16 + track.maximum_unit_length + 32, 16, 0,
      (void**)&state.scratch));
  state.scratch[15] = 1;

  const Edge264Settings settings = {
      .alloc_cb = loom_serve_media_mp4_allocate_frame,
      .free_cb = loom_serve_media_mp4_free_frame,
      .alloc_ctx = &state,
      // Decode on the calling thread; the batch owns no worker threads.
      .n_threads = 1,
  };
  iree_status_t status = loom_serve_media_mp4_decoder_status(
      edge264_open(&state.decoder, &settings));
  if (iree_status_is_ok(status)) {
    status = loom_serve_media_mp4_visit_parameter_sets(
        track.parameter_sets, loom_serve_media_mp4_decode_unit, &state);
  }
  loom_serve_media_mp4_cursor_t cursor = {0};
  while (iree_status_is_ok(status) && state.next_frame <= state.last_frame &&
         cursor.sample < track.sample_count) {
    iree_const_byte_span_t sample = iree_const_byte_span_empty();
    status = loom_serve_media_mp4_next_sample(&track, data, &cursor, &sample);
    if (iree_status_is_ok(status)) {
      status = loom_serve_media_mp4_decode_sample(&state, sample);
    }
  }
  if (iree_status_is_ok(status)) {
    status = loom_serve_media_mp4_flush(&state);
  }
  edge264_close(&state.decoder);
  iree_allocator_free_aligned(iree_allocator_system(), state.scratch);
  return status;
}

static void loom_serve_media_mp4_inspect_batch(
    iree_host_size_t count, loom_serve_media_image_inspection_t* images) {
  for (iree_host_size_t i = 0; i < count; ++i) {
    images[i].info = (loom_serve_media_image_info_t){
        .format = LOOM_SERVE_MEDIA_IMAGE_FORMAT_MP4,
        .pixel_format = LOOM_SERVE_MEDIA_IMAGE_PIXEL_FORMAT_RGB8,
        .orientation = 1,
    };
    images[i].frame_count = 0;
    images[i].frame_rate = 0.0;
    loom_serve_media_mp4_track_t track;
    images[i].status = loom_serve_media_mp4_track_read(images[i].data, &track);
    if (iree_status_is_ok(images[i].status)) {
      images[i].info.width = track.width;
      images[i].info.height = track.height;
      images[i].frame_count = track.sample_count;
      images[i].frame_rate = track.frame_rate;
    } else {
      memset(&images[i].info, 0, sizeof(images[i].info));
    }
  }
}

static void loom_serve_media_mp4_decode_batch(
    iree_host_size_t count, loom_serve_media_image_decoding_t* images) {
  for (iree_host_size_t i = 0; i < count; ++i) {
    // Frames of one payload borrow the same bytes; the first decodes them all.
    bool decoded = false;
    for (iree_host_size_t j = 0; j < i && !decoded; ++j) {
      decoded =
          loom_serve_media_mp4_same_payload(images[j].data, images[i].data);
    }
    if (decoded) {
      continue;
    }
    images[i].status = loom_serve_media_mp4_decode_payload(i, count, images);
    for (iree_host_size_t j = i + 1; j < count; ++j) {
      if (loom_serve_media_mp4_same_payload(images[j].data, images[i].data)) {
        images[j].status = iree_status_clone(images[i].status);
      }
    }
  }
}

const loom_serve_media_image_codec_t loom_serve_media_image_codec_mp4 = {
    .format = LOOM_SERVE_MEDIA_IMAGE_FORMAT_MP4,
    .mime_type = IREE_SVL("video/mp4"),
    .inspect = loom_serve_media_mp4_inspect_batch,
    .decode = loom_serve_media_mp4_decode_batch,
};
