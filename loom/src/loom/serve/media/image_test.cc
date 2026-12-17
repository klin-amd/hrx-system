// Copyright 2026 The IREE Authors
//
// Licensed under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include "loom/serve/media/image.h"

#include <algorithm>
#include <string>
#include <vector>

#include "iree/base/internal/base64.h"
#include "iree/testing/gtest.h"
#include "iree/testing/status_matchers.h"
#include "loom/serve/media/image_codec.h"

namespace {

constexpr char kPam[] =
    "UDcKV0lEVEggMgpIRUlHSFQgMgpERVBUSCAzCk1BWFZBTCAyNTUKVFVQTFRZUEUgUkdC"
    "CkVOREhEUgr/AAAA/wAAAP////8=";
constexpr char kPng[] =
    "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAIAAAD91JpzAAAAFklEQVR4nGP4z8DA8J+"
    "BkYHh////DAAe9gT9Ce00PgAAAABJRU5ErkJggg==";
constexpr char kGif[] =
    "R0lGODdhAgACAIEAAP///wD/AP8AAAAA/ywAAAAAAgACAAAIBwAFBBgAICAAOw==";
constexpr char kWebP[] =
    "UklGRiwAAABXRUJQVlA4TB8AAAAvAUAAAB8gEEjeHzqN+RcQFPwf3fxHZA/gBgwR/"
    "Q8BAA==";
constexpr char kOrientedJpeg[] =
    "/9j/4AAQSkZJRgABAQAAAQABAAD/4QAiRXhpZgAATU0AKgAAAAgAAQESAAMAAAABAAYA"
    "AAAAAAD/2wBDAAIBAQEBAQIBAQECAgICAgQDAgICAgUEBAMEBgUGBgYFBgYGBwkIBgcJ"
    "BwYGCAsICQoKCgoKBggLDAsKDAkKCgr/2wBDAQICAgICAgUDAwUKBwYHCgoKCgoKCgoK"
    "CgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgoKCgr/wAARCAADAA"
    "IDAREAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAg"
    "EDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2Jy"
    "ggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd"
    "4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1"
    "NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAEC"
    "AwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEI"
    "FEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVld"
    "YWVpjZGVmZ2hpanN0dXZ3eHl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tb"
    "a3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIR"
    "AxEAPwD9Cf8AgnB4S8CeJf8Agnj8BfEXiL4aeFNQ1DUPgv4Wub+/vfCljLNczPpNqzy"
    "SO0JZ3ZiWLEkkkk1/kf4o+MXHGE8TM8oUHhoQhjMTGMVgMAlFKtNJJLDWSS0SWiR34j"
    "ww8Os/rzzPM8qw9fE126lWrUpRnUqVJvmnUqTknKc5yblOcm5Sk2222f/Z";
constexpr char kAnimatedGif[] =
    "R0lGODlhAgACAIEAAP///wD/AP8AAAAA/yH/C05FVFNDQVBFMi4wAwEAAAAh+QQAAQAA"
    "ACwAAAAAAgACAAAIBwAFBBgAICAAIfkEAQEAAQAsAAAAAAIAAgCBAQIDAAAAAAAAAAAA"
    "CAYAAQgEEBAAOw==";
constexpr char kAnimatedWebP[] =
    "UklGRpgAAABXRUJQVlA4WAoAAAACAAAAAQAAAQAAQU5JTQYAAAAAAAAAAABBTk1GOAAA"
    "AAAAAAAAAAEAAAEAAAoAAAJWUDhMHwAAAC8BQAAAHyAQSN4fOo35FxAU/B/d/EdkD+AG"
    "DBH9DwEAQU5NRiwAAAAAAAAAAAABAAABAAAKAAAAVlA4TBQAAAAvAUAAAAdQgVQIIAAK"
    "mv7HiIj+Bw==";
constexpr char kAnimatedPng[] =
    "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAIAAAD91JpzAAAACGFjVEwAAAACAAAAAPON"
    "k3AAAAAaZmNUTAAAAAAAAAACAAAAAgAAAAAAAAAAAAEAZAAAqh06KgAAABZJREFUeJxj"
    "+M/AwPCfgZGB4f///wwAHvYE/QntND4AAAAaZmNUTAAAAAEAAAACAAAAAgAAAAAAAAAA"
    "AAEAZAAAMW7Q/gAAABpmZEFUAAAAAnicY2RkYmZgYGBiYGBgYGAAAABwAAqS4G35AAAA"
    "AElFTkSuQmCC";
// A 36x28, 6 fps, 16-frame H.264 High clip in an MP4 container. Its B-frames
// make decode order differ from display order, and its 48x32 coded picture is
// cropped to the display geometry.
constexpr char kMp4[] =
    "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"
    "AAAAAAAACGlsc3Q=";
// SHA-256 of each display-order frame of kMp4 as packed RGB, taken from the
// frames OpenCV reads from the same clip through FFmpeg.
constexpr const char* kMp4Frames[] = {
    "829b4f36a39be9899699e3b893e521eaa218ab5b42f434b13447ada37742553b",
    "4f9501d24b791076e2dd912c91fb3d80045cb469e9253bee93fa9adfc3710a9b",
    "1e462f38e35688e27168b68676db441b29e2d12999b3ea19cb2ef8c9dbd10899",
    "6c412bbb2529c9d13f21da05c576e64d26d3dd42bd94f72729db32dec70b03df",
    "9b39b15f90ba84a7d9c8da5850eb08fc44f37fd4c00ba96c4e53caa53a91c35a",
    "cfeaea925909a20c875f500b9f7ca91d39e2f6ef2e72a14a68327c465043435b",
    "bcab5cac380f8efe1cfceadac466ea3bc0b8a21fc4ff80f0040c663b1a719312",
    "48e55b3188b9f947671f598edb959c9d764835259b1b00010a2b5133352c64aa",
    "d9d1da8320b65d66dcb0a1a497f3e9518749c2b7dc83a2e705bae1a89add2989",
    "22b6a6103dde896585047319b148f81960c1f49a812342a44a1521df02b525a8",
    "277bcbb340ad30036529e295b710610dad58fd4d4d30ff73169c812fef2ac48b",
    "c8613c9e8118b505f1f6484fb891e6efbc8d276203302ac9014b28e699708472",
    "6070a3b57f04ccc914c06ab1048d1863e9b81d37263736a396262b59ef55d94b",
    "03c557c39329025eca9b18dafbff7d27cb2a0e26b8358038ae028d3be120694d",
    "fa1b60c6b760cd5e4612f5af6609e468f5b61a4bfda1c0fda226742d99eaa02d",
    "1801a398888261c3bed252279bcc67c8eea186b1a5ce15f98c78c1226252a4c6",
};

constexpr loom_serve_media_image_limits_t kLimits = {
    .compressed_bytes = 2048,
    .width = 64,
    .height = 64,
    .pixels = 4096,
};

std::string DataUrl(const char* media_type, const char* encoded) {
  return std::string("data:") + media_type + ";base64," + encoded;
}

iree_string_view_t View(const std::string& value) {
  return iree_make_string_view(value.data(), value.size());
}

std::string Hex(const loom_serve_media_digest_t& digest) {
  static const char kDigits[] = "0123456789abcdef";
  std::string text;
  for (const uint8_t byte : digest.bytes) {
    text.push_back(kDigits[byte >> 4]);
    text.push_back(kDigits[byte & 15]);
  }
  return text;
}

std::string PixelDigest(const std::vector<uint8_t>& pixels) {
  loom_serve_media_digest_t digest;
  loom_serve_media_digest_compute(
      iree_make_const_byte_span(pixels.data(), pixels.size()), &digest);
  return Hex(digest);
}

// One display-order frame of a base64 MP4 payload, kMp4 unless given.
loom_serve_media_image_source_t Mp4Frame(
    uint32_t frame, iree_string_view_t encoded = iree_make_cstring_view(kMp4)) {
  return {
      .value = encoded,
      .format = LOOM_SERVE_MEDIA_IMAGE_FORMAT_MP4,
      .frame = frame,
  };
}

class ImageInput {
 public:
  ImageInput() = default;
  ImageInput(const ImageInput&) = delete;
  ImageInput& operator=(const ImageInput&) = delete;
  ~ImageInput() { loom_serve_media_image_input_deinitialize(&input_); }

  iree_status_t Initialize(const std::string& url) {
    return Initialize(loom_serve_media_image_source_from_data_url(View(url)));
  }

  iree_status_t Initialize(loom_serve_media_image_source_t source) {
    return loom_serve_media_image_input_initialize(
        source, &kLimits, iree_allocator_system(), &input_);
  }

  const loom_serve_media_image_info_t& info() const { return input_.info; }

  iree_status_t Decode(std::vector<uint8_t>& pixels) const {
    const loom_serve_media_image_input_t* input = &input_;
    const auto destination = iree_make_byte_span(pixels.data(), pixels.size());
    iree_status_t status;
    IREE_RETURN_IF_ERROR(loom_serve_media_image_decode_batch(
        1, &input, &destination, iree_allocator_system(), &status));
    return status;
  }

 private:
  // Inspected compressed bytes owned through the final decode.
  loom_serve_media_image_input_t input_ = {};
};

bool Available(loom_serve_media_image_format_t format, const std::string& url) {
  if (loom_serve_media_image_codec(format)) {
    return true;
  }
  loom_serve_media_image_info_t info;
  IREE_EXPECT_STATUS_IS(
      IREE_STATUS_UNIMPLEMENTED,
      loom_serve_media_image_inspect(
          loom_serve_media_image_source_from_data_url(View(url)), &kLimits,
          iree_allocator_system(), &info));
  EXPECT_EQ(info.width, 0u);
  EXPECT_EQ(info.height, 0u);
  return false;
}

bool Mp4Available() {
  if (loom_serve_media_image_codec(LOOM_SERVE_MEDIA_IMAGE_FORMAT_MP4)) {
    return true;
  }
  loom_serve_media_video_info_t video;
  IREE_EXPECT_STATUS_IS(
      IREE_STATUS_UNIMPLEMENTED,
      loom_serve_media_video_inspect(Mp4Frame(0), &kLimits,
                                     iree_allocator_system(), &video));
  EXPECT_EQ(video.frame_count, 0u);
  EXPECT_EQ(video.payload.width, 0u);
  return false;
}

TEST(ImageTest, RegistryMatchesBuildConfiguration) {
  const loom_serve_media_image_codec_t* const* codecs = nullptr;
  const size_t count = loom_serve_media_image_codecs(&codecs);
  EXPECT_EQ(count, LOOM_SERVE_IMAGE_INPUT + LOOM_SERVE_IMAGE_CODEC_PNG +
                       LOOM_SERVE_IMAGE_CODEC_JPEG +
                       LOOM_SERVE_IMAGE_CODEC_GIF +
                       LOOM_SERVE_IMAGE_CODEC_WEBP +
                       LOOM_SERVE_VIDEO_CODEC_H264);
  for (size_t i = 0; i < count; ++i) {
    EXPECT_EQ(loom_serve_media_image_codec(codecs[i]->format), codecs[i]);
    const bool is_container =
        codecs[i]->format == LOOM_SERVE_MEDIA_IMAGE_FORMAT_MP4;
    EXPECT_TRUE(iree_string_view_starts_with(
        codecs[i]->mime_type,
        is_container ? IREE_SV("video/") : IREE_SV("image/")));
    for (size_t j = i + 1; j < count; ++j) {
      EXPECT_NE(codecs[i]->format, codecs[j]->format);
    }
  }
}

TEST(ImageTest, BareBase64PreservesIdentityAndPixels) {
  const char* mime[] = {"image/png", "image/jpeg", "image/gif", "image/webp",
                        "image/x-portable-arbitrarymap"};
  const char* encoded[] = {kPng, kOrientedJpeg, kGif, kWebP, kPam};
  const loom_serve_media_image_format_t formats[] = {
      LOOM_SERVE_MEDIA_IMAGE_FORMAT_PNG, LOOM_SERVE_MEDIA_IMAGE_FORMAT_JPEG,
      LOOM_SERVE_MEDIA_IMAGE_FORMAT_GIF, LOOM_SERVE_MEDIA_IMAGE_FORMAT_WEBP,
      LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM};
  for (size_t i = 0; i < IREE_ARRAYSIZE(formats); ++i) {
    SCOPED_TRACE(mime[i]);
    const std::string url = DataUrl(mime[i], encoded[i]);
    if (!Available(formats[i], url)) {
      continue;
    }
    ImageInput from_url;
    ImageInput from_base64;
    IREE_ASSERT_OK(from_url.Initialize(url));
    const loom_serve_media_image_source_t source = {
        .value = iree_make_cstring_view(encoded[i]),
        .format = formats[i],
    };
    IREE_ASSERT_OK(from_base64.Initialize(source));
    EXPECT_TRUE(loom_serve_media_digest_equal(&from_url.info().digest,
                                              &from_base64.info().digest));
    std::vector<uint8_t> expected(from_url.info().pixel_length);
    std::vector<uint8_t> actual(from_base64.info().pixel_length);
    IREE_ASSERT_OK(from_url.Decode(expected));
    IREE_ASSERT_OK(from_base64.Decode(actual));
    EXPECT_EQ(actual, expected);
    auto limits = kLimits;
    limits.compressed_bytes = from_url.info().compressed_length - 1;
    loom_serve_media_image_info_t info = {};
    IREE_EXPECT_STATUS_IS(IREE_STATUS_INVALID_ARGUMENT,
                          loom_serve_media_image_inspect(
                              source, &limits, iree_allocator_system(), &info));
    EXPECT_EQ(info.pixel_length, 0u);
  }
}

TEST(ImageTest, PreservesStraightAlphaForDevicePreprocessing) {
  struct loom_serve_test_image_case_t {
    // Data URL MIME type.
    const char* mime;
    // Base64-compressed input.
    const char* bytes;
    // Required build-selected provider.
    loom_serve_media_image_format_t format;
  };
  const loom_serve_test_image_case_t cases[] = {
      {"image/x-portable-arbitrarymap",
       "UDcKV0lEVEggMgpIRUlHSFQgMgpERVBUSCA0Ck1BWFZBTCAyNTUKVFVQTFRZUEUgUkdC"
       "X0FMUEhBCkVOREhEUgoKFB4AKDI8gEZQWv9kbnjI",
       LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM},
      {"image/png",
       "iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAYAAABytg0kAAAAGklEQVR4nGPkEpFjkJOTa2C"
       "xsbH5LycndxIAGOoD8lwtzTkAAAAASUVORK5CYII=",
       LOOM_SERVE_MEDIA_IMAGE_FORMAT_PNG},
      {"image/webp",
       "UklGRiwAAABXRUJQVlA4TB8AAAAvAUAAEB9wCo8reNRDIEA4Z89VwO2DbIAyVZhF9D92AA="
       "=",
       LOOM_SERVE_MEDIA_IMAGE_FORMAT_WEBP},
  };
  for (const auto& item : cases) {
    const std::string url = DataUrl(item.mime, item.bytes);
    if (!Available(item.format, url)) {
      continue;
    }
    ImageInput image;
    IREE_ASSERT_OK(image.Initialize(url));
    const auto& info = image.info();
    EXPECT_EQ(info.pixel_format, LOOM_SERVE_MEDIA_IMAGE_PIXEL_FORMAT_RGBA8);
    std::vector<uint8_t> pixels(info.pixel_length);
    IREE_ASSERT_OK(image.Decode(pixels));
    EXPECT_EQ(pixels, (std::vector<uint8_t>{10, 20, 30, 0, 40, 50, 60, 128, 70,
                                            80, 90, 255, 100, 110, 120, 200}));
  }
}

TEST(ImageTest, PreservesGifTransparency) {
  const std::string url =
      DataUrl("image/gif",
              "R0lGODlhAgACAIEAAAH+"
              "AAL9AQAAAAAAACH5BAEAAAAALAAAAAACAAIAAAgHAAEACBAgIAA7");
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_GIF, url)) {
    return;
  }
  ImageInput image;
  IREE_ASSERT_OK(image.Initialize(url));
  const auto& info = image.info();
  EXPECT_EQ(info.pixel_format, LOOM_SERVE_MEDIA_IMAGE_PIXEL_FORMAT_RGBA8);
  std::vector<uint8_t> pixels(info.pixel_length);
  IREE_ASSERT_OK(image.Decode(pixels));
  EXPECT_EQ(pixels, (std::vector<uint8_t>{1, 254, 0, 0, 1, 254, 0, 0, 2, 253, 1,
                                          255, 2, 253, 1, 255}));
}

TEST(ImageTest, GifLibraryAlreadyDeinterlacesRows) {
  const std::string url =
      DataUrl("image/gif",
              "R0lGODdhEAAQAIMAAAH+"
              "AAL9AQP8AQT7AgX6Agb5Awf4Awj3BAn2BAr1BQv0BQzzBg3yBg7xBw/"
              "wBxDvCCwAAAAAEAAQAEAIbwABCBxIsCAABAgTKlyIgIDDhxAjEmBAsaLFiwwEaNz"
              "IsaMAAyBDihxpQIHJkyhTKnDAsqXLlw4CyJxJs2aAAThz6tw5oIDPn0CDFjhAtKj"
              "RowcSKF3KtGmCBVCjSp26oIHVq1izNnjAtavXrw8CAgA7");
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_GIF, url)) {
    return;
  }
  ImageInput image;
  IREE_ASSERT_OK(image.Initialize(url));
  const auto& info = image.info();
  ASSERT_EQ(info.width, 16u);
  ASSERT_EQ(info.height, 16u);
  std::vector<uint8_t> pixels(info.pixel_length);
  IREE_ASSERT_OK(image.Decode(pixels));
  for (uint32_t row = 0; row < 16; ++row) {
    for (uint32_t column = 0; column < 16; ++column) {
      const auto* pixel = pixels.data() + (row * 16 + column) * 3;
      EXPECT_EQ(pixel[0], row + 1);
      EXPECT_EQ(pixel[1], 254 - row);
      EXPECT_EQ(pixel[2], (row + 1) / 2);
    }
  }
}

TEST(ImageTest, CodecBatchKeepsIndependentResultsAndDestinations) {
  const std::string url = DataUrl("image/x-portable-arbitrarymap", kPam);
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM, url)) {
    return;
  }
  const auto* codec =
      loom_serve_media_image_codec(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM);
  std::vector<uint8_t> compressed(iree_base64_decoded_size(IREE_SV(kPam)));
  size_t written = 0;
  IREE_ASSERT_OK(iree_base64_decode(
      IREE_SV(kPam), iree_make_byte_span(compressed.data(), compressed.size()),
      &written));
  loom_serve_media_image_inspection_t inspections[3] = {};
  inspections[0].data = iree_make_const_byte_span(compressed.data(), written);
  inspections[1].data = iree_make_const_byte_span("bad", 3);
  inspections[2].data = inspections[0].data;
  codec->inspect(3, inspections);
  IREE_ASSERT_OK(inspections[0].status);
  IREE_EXPECT_STATUS_IS(IREE_STATUS_INVALID_ARGUMENT, inspections[1].status);
  IREE_ASSERT_OK(inspections[2].status);
  uint8_t pixels[24] = {};
  loom_serve_media_image_decoding_t decoding[2] = {};
  for (size_t i = 0; i < 2; ++i) {
    decoding[i].data = inspections[0].data;
    decoding[i].info = &inspections[0].info;
    decoding[i].pixels = iree_make_byte_span(pixels + i * 12, 12);
  }
  codec->decode(2, decoding);
  IREE_ASSERT_OK(decoding[0].status);
  IREE_ASSERT_OK(decoding[1].status);
  EXPECT_EQ(
      std::vector<uint8_t>(pixels, pixels + 24),
      (std::vector<uint8_t>{255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255,
                            255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255}));
}

TEST(ImageTest, InspectsAndDecodesLosslessFormats) {
  struct loom_serve_test_image_case_t {
    // Data URL MIME type.
    const char* media_type;
    // Base64-compressed input.
    const char* encoded;
    // Required build-selected provider.
    loom_serve_media_image_format_t format;
  };
  const loom_serve_test_image_case_t cases[] = {
      {"image/x-portable-arbitrarymap", kPam,
       LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM},
      {"image/png", kPng, LOOM_SERVE_MEDIA_IMAGE_FORMAT_PNG},
      {"image/gif", kGif, LOOM_SERVE_MEDIA_IMAGE_FORMAT_GIF},
      {"image/webp", kWebP, LOOM_SERVE_MEDIA_IMAGE_FORMAT_WEBP}};
  const std::vector<uint8_t> expected = {255, 0, 0,   0,   255, 0,
                                         0,   0, 255, 255, 255, 255};
  for (const loom_serve_test_image_case_t& test_case : cases) {
    SCOPED_TRACE(test_case.media_type);
    const std::string url = DataUrl(test_case.media_type, test_case.encoded);
    if (!Available(test_case.format, url)) {
      continue;
    }
    ImageInput image;
    IREE_ASSERT_OK(image.Initialize(url));
    const auto& info = image.info();
    EXPECT_EQ(info.format, test_case.format);
    EXPECT_EQ(info.width, 2u);
    EXPECT_EQ(info.height, 2u);
    EXPECT_EQ(info.display_width, 2u);
    EXPECT_EQ(info.display_height, 2u);
    EXPECT_EQ(info.orientation, 1u);

    std::vector<uint8_t> pixels(info.pixel_length);
    IREE_ASSERT_OK(image.Decode(pixels));
    EXPECT_EQ(pixels, expected);
  }
}

TEST(ImageTest, MixedBatchPreservesOrdinalsAndIsolatesDestinationErrors) {
  const char* mime_types[] = {"image/x-portable-arbitrarymap", "image/png",
                              "image/gif", "image/webp", "image/jpeg"};
  const char* encoded[] = {kPam, kPng, kGif, kWebP, kOrientedJpeg};
  const loom_serve_media_image_format_t formats[] = {
      LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM, LOOM_SERVE_MEDIA_IMAGE_FORMAT_PNG,
      LOOM_SERVE_MEDIA_IMAGE_FORMAT_GIF, LOOM_SERVE_MEDIA_IMAGE_FORMAT_WEBP,
      LOOM_SERVE_MEDIA_IMAGE_FORMAT_JPEG};
  loom_serve_media_image_input_t storage[IREE_ARRAYSIZE(formats)] = {};
  std::vector<const loom_serve_media_image_input_t*> inputs;
  std::vector<std::vector<uint8_t>> buffers;
  for (size_t i = 0; i < IREE_ARRAYSIZE(formats); ++i) {
    const auto url = DataUrl(mime_types[i], encoded[i]);
    if (!Available(formats[i], url)) {
      continue;
    }
    IREE_ASSERT_OK(loom_serve_media_image_input_initialize(
        loom_serve_media_image_source_from_data_url(View(url)), &kLimits,
        iree_allocator_system(), &storage[i]));
    const auto& info = storage[i].info;
    EXPECT_EQ(info.pixel_length, info.width * info.height * info.pixel_format);
    EXPECT_EQ(storage[i].allocation_size, url.size());
    EXPECT_LT(storage[i].encoded.data_length, storage[i].allocation_size);
    for (size_t repeat = 0; repeat < 3; ++repeat) {
      inputs.push_back(&storage[i]);
      buffers.emplace_back(info.pixel_length, 0x5a);
      // A rejected destination between valid images must neither corrupt the
      // ordinal mapping nor keep its siblings from being decoded.
      if (repeat == 1) {
        buffers.back().pop_back();
      }
    }
  }
  std::vector<iree_byte_span_t> destinations;
  for (auto& buffer : buffers) {
    destinations.push_back(iree_make_byte_span(buffer.data(), buffer.size()));
  }
  std::vector<iree_status_t> statuses(inputs.size());
  IREE_ASSERT_OK(loom_serve_media_image_decode_batch(
      inputs.size(), inputs.data(), destinations.data(),
      iree_allocator_system(), statuses.data()));
  const std::vector<uint8_t> lossless = {255, 0, 0,   0,   255, 0,
                                         0,   0, 255, 255, 255, 255};
  for (size_t i = 0; i < inputs.size(); ++i) {
    if (i % 3 == 1) {
      IREE_EXPECT_STATUS_IS(IREE_STATUS_INVALID_ARGUMENT, statuses[i]);
      EXPECT_EQ(buffers[i], std::vector<uint8_t>(buffers[i].size(), 0x5a));
    } else {
      IREE_EXPECT_OK(statuses[i]);
      if (inputs[i]->info.format != LOOM_SERVE_MEDIA_IMAGE_FORMAT_JPEG) {
        EXPECT_EQ(buffers[i], lossless);
      }
      if (i % 3 == 2) {
        EXPECT_EQ(buffers[i], buffers[i - 2]);
      }
    }
  }
  for (auto& input : storage) {
    loom_serve_media_image_input_deinitialize(&input);
    EXPECT_EQ(input.allocation, nullptr);
    EXPECT_EQ(input.encoded.data_length, 0u);
  }
}

TEST(ImageTest, BatchAllocationFailureDoesNotStartAnyImage) {
  const auto url = DataUrl("image/x-portable-arbitrarymap", kPam);
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM, url)) {
    return;
  }
  loom_serve_media_image_input_t input;
  IREE_ASSERT_OK(loom_serve_media_image_input_initialize(
      loom_serve_media_image_source_from_data_url(View(url)), &kLimits,
      iree_allocator_system(), &input));
  const loom_serve_media_image_input_t* inputs[] = {&input};
  std::vector<uint8_t> pixels(12, 0x5a);
  const auto destination = iree_make_byte_span(pixels.data(), pixels.size());
  iree_status_t status;
  IREE_EXPECT_STATUS_IS(
      IREE_STATUS_INVALID_ARGUMENT,
      loom_serve_media_image_decode_batch(1, inputs, &destination,
                                          iree_allocator_null(), &status));
  IREE_EXPECT_OK(status);
  EXPECT_EQ(pixels, std::vector<uint8_t>(12, 0x5a));
  loom_serve_media_image_input_deinitialize(&input);
}

TEST(ImageTest, PreservesOrientationForDeviceSampling) {
  const std::string url = DataUrl("image/jpeg", kOrientedJpeg);
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_JPEG, url)) {
    return;
  }
  ImageInput image;
  IREE_ASSERT_OK(image.Initialize(url));
  const auto& info = image.info();
  EXPECT_EQ(info.format, LOOM_SERVE_MEDIA_IMAGE_FORMAT_JPEG);
  EXPECT_EQ(info.width, 2u);
  EXPECT_EQ(info.height, 3u);
  EXPECT_EQ(info.display_width, 3u);
  EXPECT_EQ(info.display_height, 2u);
  EXPECT_EQ(info.orientation, 6u);

  std::vector<uint8_t> pixels(info.pixel_length);
  IREE_ASSERT_OK(image.Decode(pixels));
  EXPECT_EQ(pixels.size(), 18u);
}

TEST(ImageTest, RejectsJpegWarningsWithoutProcessDiagnostics) {
  if (!loom_serve_media_image_codec(LOOM_SERVE_MEDIA_IMAGE_FORMAT_JPEG)) {
    return;
  }
  std::string truncated = kOrientedJpeg;
  truncated.resize(truncated.size() - 4);
  const std::string url = DataUrl("image/jpeg", truncated.c_str());
  ImageInput image;
  ::testing::internal::CaptureStderr();
  iree_status_t status = image.Initialize(url);
  if (iree_status_is_ok(status)) {
    std::vector<uint8_t> pixels(image.info().pixel_length);
    status = image.Decode(pixels);
  }
  const std::string process_diagnostics =
      ::testing::internal::GetCapturedStderr();
  IREE_EXPECT_STATUS_IS(IREE_STATUS_INVALID_ARGUMENT, status);
  EXPECT_TRUE(process_diagnostics.empty()) << process_diagnostics;
}

TEST(ImageTest, RejectsPngErrorsWithoutProcessDiagnostics) {
  const auto* codec =
      loom_serve_media_image_codec(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PNG);
  if (!codec) {
    return;
  }
  std::vector<uint8_t> compressed(iree_base64_decoded_size(IREE_SV(kPng)));
  size_t written = 0;
  IREE_ASSERT_OK(iree_base64_decode(
      IREE_SV(kPng), iree_make_byte_span(compressed.data(), compressed.size()),
      &written));
  compressed.resize(written);
  loom_serve_media_image_inspection_t inspection = {
      .data = iree_make_const_byte_span(compressed.data(), compressed.size()),
  };
  codec->inspect(1, &inspection);
  IREE_ASSERT_OK(inspection.status);
  // Corrupt the IDAT CRC after inspection so realization owns the error.
  const uint8_t idat_type[] = {'I', 'D', 'A', 'T'};
  const auto idat = std::search(compressed.begin(), compressed.end(),
                                std::begin(idat_type), std::end(idat_type));
  ASSERT_NE(idat, compressed.end());
  const size_t type_offset = idat - compressed.begin();
  ASSERT_GE(type_offset, 4u);
  const uint32_t length = (uint32_t)compressed[type_offset - 4] << 24 |
                          (uint32_t)compressed[type_offset - 3] << 16 |
                          (uint32_t)compressed[type_offset - 2] << 8 |
                          (uint32_t)compressed[type_offset - 1];
  const size_t crc_offset = type_offset + sizeof(idat_type) + length;
  ASSERT_LT(crc_offset, compressed.size());
  compressed[crc_offset] ^= 1;
  std::vector<uint8_t> pixels((size_t)inspection.info.width *
                              inspection.info.height *
                              inspection.info.pixel_format);
  loom_serve_media_image_decoding_t decoding = {
      .data = iree_make_const_byte_span(compressed.data(), compressed.size()),
      .info = &inspection.info,
      .pixels = iree_make_byte_span(pixels.data(), pixels.size()),
  };
  ::testing::internal::CaptureStderr();
  codec->decode(1, &decoding);
  const std::string process_diagnostics =
      ::testing::internal::GetCapturedStderr();
  IREE_EXPECT_STATUS_IS(IREE_STATUS_INVALID_ARGUMENT, decoding.status);
  EXPECT_TRUE(process_diagnostics.empty()) << process_diagnostics;
}

TEST(ImageTest, DecodesIntoCallerOwnedExactStorage) {
  const std::string url = DataUrl("image/x-portable-arbitrarymap", kPam);
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM, url)) {
    return;
  }
  ImageInput image;
  IREE_ASSERT_OK(image.Initialize(url));
  std::vector<uint8_t> pixels(12);
  IREE_ASSERT_OK(image.Decode(pixels));
  EXPECT_EQ(pixels, (std::vector<uint8_t>{255, 0, 0, 0, 255, 0, 0, 0, 255, 255,
                                          255, 255}));

  pixels.pop_back();
  IREE_EXPECT_STATUS_IS(IREE_STATUS_INVALID_ARGUMENT, image.Decode(pixels));
}

TEST(ImageTest, AcceptsEscapedJsonStringContent) {
  std::string url = DataUrl("image/x-portable-arbitrarymap", kPam);
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM, url)) {
    return;
  }
  for (iree_host_size_t position = 0;
       (position = url.find('/', position)) != std::string::npos;
       position += 2) {
    url.replace(position, 1, "\\/");
  }
  loom_serve_media_image_info_t info;
  IREE_ASSERT_OK(loom_serve_media_image_inspect(
      loom_serve_media_image_source_from_data_url(View(url)), &kLimits,
      iree_allocator_system(), &info));
  EXPECT_EQ(info.width, 2u);
  EXPECT_EQ(info.height, 2u);
}

TEST(ImageTest, RejectsAnimationsBeforePixelAllocation) {
  const std::string urls[] = {DataUrl("image/png", kAnimatedPng),
                              DataUrl("image/gif", kAnimatedGif),
                              DataUrl("image/webp", kAnimatedWebP)};
  const loom_serve_media_image_format_t formats[] = {
      LOOM_SERVE_MEDIA_IMAGE_FORMAT_PNG, LOOM_SERVE_MEDIA_IMAGE_FORMAT_GIF,
      LOOM_SERVE_MEDIA_IMAGE_FORMAT_WEBP};
  for (size_t i = 0; i < IREE_ARRAYSIZE(formats); ++i) {
    const std::string& url = urls[i];
    if (!Available(formats[i], url)) {
      continue;
    }
    loom_serve_media_image_info_t info;
    IREE_EXPECT_STATUS_IS(
        IREE_STATUS_INVALID_ARGUMENT,
        loom_serve_media_image_inspect(
            loom_serve_media_image_source_from_data_url(View(url)), &kLimits,
            iree_allocator_system(), &info));
  }
}

TEST(ImageTest, RejectsMimeSignatureMismatch) {
  loom_serve_media_image_info_t info;
  const std::string mismatch = DataUrl("image/x-portable-arbitrarymap", kPng);
  if (Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM, mismatch)) {
    IREE_EXPECT_STATUS_IS(
        IREE_STATUS_INVALID_ARGUMENT,
        loom_serve_media_image_inspect(
            loom_serve_media_image_source_from_data_url(View(mismatch)),
            &kLimits, iree_allocator_system(), &info));
  }
}

TEST(ImageTest, RequestBoundsAreInvalidInputAndLeaveInspectionReusable) {
  const std::string pam = DataUrl("image/x-portable-arbitrarymap", kPam);
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM, pam)) {
    return;
  }
  // The last two limits exercise rejection before and after base64 sizing.
  const loom_serve_media_image_limits_t limits[] = {
      {.compressed_bytes = 2048, .width = 1, .height = 64, .pixels = 4096},
      {.compressed_bytes = 2048, .width = 64, .height = 1, .pixels = 4096},
      {.compressed_bytes = 2048, .width = 64, .height = 64, .pixels = 3},
      {.compressed_bytes = 1, .width = 64, .height = 64, .pixels = 4096},
      {
          .compressed_bytes =
              iree_base64_decoded_size(iree_make_cstring_view(kPam)) - 1,
          .width = 64,
          .height = 64,
          .pixels = 4096,
      },
  };
  for (const auto& limit : limits) {
    loom_serve_media_image_info_t info;
    IREE_EXPECT_STATUS_IS(
        IREE_STATUS_INVALID_ARGUMENT,
        loom_serve_media_image_inspect(
            loom_serve_media_image_source_from_data_url(View(pam)), &limit,
            iree_allocator_system(), &info));
    EXPECT_EQ(info.width, 0u);
    EXPECT_EQ(info.height, 0u);
    IREE_ASSERT_OK(loom_serve_media_image_inspect(
        loom_serve_media_image_source_from_data_url(View(pam)), &kLimits,
        iree_allocator_system(), &info));
    EXPECT_EQ(info.width, 2u);
    EXPECT_EQ(info.height, 2u);
  }
}

TEST(ImageTest, OwnsInspectedBytesAfterTransportReuse) {
  std::string pam = DataUrl("image/x-portable-arbitrarymap", kPam);
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM, pam)) {
    return;
  }
  ImageInput image;
  IREE_ASSERT_OK(image.Initialize(pam));
  const auto identity = image.info().digest;
  pam.assign(pam.size(), '?');
  std::vector<uint8_t> pixels(image.info().pixel_length);
  IREE_ASSERT_OK(image.Decode(pixels));
  EXPECT_TRUE(loom_serve_media_digest_equal(&identity, &image.info().digest));
  EXPECT_EQ(pixels, (std::vector<uint8_t>{255, 0, 0, 0, 255, 0, 0, 0, 255, 255,
                                          255, 255}));
}

TEST(ImageTest, InspectsContainerOnceForEveryFrame) {
  if (!Mp4Available()) {
    return;
  }
  loom_serve_media_video_info_t video;
  IREE_ASSERT_OK(loom_serve_media_video_inspect(
      Mp4Frame(0), &kLimits, iree_allocator_system(), &video));
  EXPECT_EQ(video.frame_count, IREE_ARRAYSIZE(kMp4Frames));
  EXPECT_EQ(video.frame_rate, 6.0);
  EXPECT_EQ(video.payload.format, LOOM_SERVE_MEDIA_IMAGE_FORMAT_MP4);
  EXPECT_EQ(video.payload.pixel_format,
            LOOM_SERVE_MEDIA_IMAGE_PIXEL_FORMAT_RGB8);
  EXPECT_EQ(video.payload.width, 36u);
  EXPECT_EQ(video.payload.height, 28u);
  EXPECT_EQ(video.payload.display_width, 36u);
  EXPECT_EQ(video.payload.display_height, 28u);
  EXPECT_EQ(video.payload.orientation, 1u);
  EXPECT_EQ(video.payload.compressed_length, 1694u);
  EXPECT_EQ(video.payload.pixel_length, 36u * 28u * 3u);

  // Every frame has its own identity, and none of them is the payload's.
  std::vector<std::string> identities = {Hex(video.payload.digest)};
  for (uint32_t frame = 0; frame < video.frame_count; ++frame) {
    SCOPED_TRACE(frame);
    loom_serve_media_image_info_t derived;
    IREE_ASSERT_OK(loom_serve_media_video_frame_info(&video, frame, &derived));
    loom_serve_media_image_info_t inspected;
    IREE_ASSERT_OK(loom_serve_media_image_inspect(
        Mp4Frame(frame), &kLimits, iree_allocator_system(), &inspected));
    EXPECT_EQ(derived.frame, frame);
    EXPECT_EQ(inspected.frame, frame);
    EXPECT_EQ(inspected.width, derived.width);
    EXPECT_EQ(inspected.height, derived.height);
    EXPECT_EQ(inspected.pixel_length, derived.pixel_length);
    EXPECT_TRUE(
        loom_serve_media_digest_equal(&inspected.digest, &derived.digest));
    identities.push_back(Hex(derived.digest));
  }
  std::sort(identities.begin(), identities.end());
  EXPECT_EQ(std::adjacent_find(identities.begin(), identities.end()),
            identities.end());

  loom_serve_media_image_info_t info;
  IREE_EXPECT_STATUS_IS(
      IREE_STATUS_INVALID_ARGUMENT,
      loom_serve_media_video_frame_info(&video, video.frame_count, &info));
  EXPECT_EQ(info.width, 0u);
  IREE_EXPECT_STATUS_IS(
      IREE_STATUS_INVALID_ARGUMENT,
      loom_serve_media_image_inspect(Mp4Frame(video.frame_count), &kLimits,
                                     iree_allocator_system(), &info));
  EXPECT_EQ(info.width, 0u);
}

TEST(ImageTest, DecodesBorrowedContainerFramesInOnePass) {
  if (!Mp4Available()) {
    return;
  }
  loom_serve_media_video_info_t video;
  IREE_ASSERT_OK(loom_serve_media_video_inspect(
      Mp4Frame(0), &kLimits, iree_allocator_system(), &video));
  ASSERT_EQ(video.frame_count, IREE_ARRAYSIZE(kMp4Frames));
  // One input owns the compressed payload and the other frames borrow it, the
  // way a request holds a clip.
  std::vector<loom_serve_media_image_input_t> storage(video.frame_count);
  IREE_ASSERT_OK(loom_serve_media_image_input_initialize(
      Mp4Frame(0), &kLimits, iree_allocator_system(), &storage[0]));
  for (uint32_t frame = 1; frame < video.frame_count; ++frame) {
    loom_serve_media_image_info_t info;
    IREE_ASSERT_OK(loom_serve_media_video_frame_info(&video, frame, &info));
    loom_serve_media_image_input_borrow(&storage[0], &info, &storage[frame]);
    EXPECT_EQ(storage[frame].allocation, nullptr);
    EXPECT_EQ(storage[frame].encoded.data, storage[0].encoded.data);
  }
  // A cohort names frames by index, so it need not list them in display order.
  std::vector<const loom_serve_media_image_input_t*> inputs;
  std::vector<std::vector<uint8_t>> buffers;
  for (uint32_t frame = video.frame_count; frame-- > 0;) {
    inputs.push_back(&storage[frame]);
    buffers.emplace_back(storage[frame].info.pixel_length);
  }
  std::vector<iree_byte_span_t> destinations;
  for (auto& buffer : buffers) {
    destinations.push_back(iree_make_byte_span(buffer.data(), buffer.size()));
  }
  std::vector<iree_status_t> statuses(inputs.size());
  IREE_ASSERT_OK(loom_serve_media_image_decode_batch(
      inputs.size(), inputs.data(), destinations.data(),
      iree_allocator_system(), statuses.data()));
  for (size_t i = 0; i < inputs.size(); ++i) {
    SCOPED_TRACE(inputs[i]->info.frame);
    IREE_EXPECT_OK(statuses[i]);
    EXPECT_EQ(PixelDigest(buffers[i]), kMp4Frames[inputs[i]->info.frame]);
  }
  for (auto& input : storage) {
    loom_serve_media_image_input_deinitialize(&input);
  }
}

TEST(ImageTest, ContainerCohortMixesPayloadCopiesAndIsolatesDestinationErrors) {
  if (!Mp4Available()) {
    return;
  }
  // Two independently opened frames hold separate copies of the payload. One
  // borrower repeats its owner's frame; the other has a short destination.
  loom_serve_media_image_input_t storage[4] = {};
  IREE_ASSERT_OK(loom_serve_media_image_input_initialize(
      Mp4Frame(11), &kLimits, iree_allocator_system(), &storage[0]));
  IREE_ASSERT_OK(loom_serve_media_image_input_initialize(
      Mp4Frame(3), &kLimits, iree_allocator_system(), &storage[1]));
  EXPECT_NE(storage[0].encoded.data, storage[1].encoded.data);
  loom_serve_media_image_input_borrow(&storage[0], &storage[0].info,
                                      &storage[2]);
  loom_serve_media_image_input_borrow(&storage[1], &storage[1].info,
                                      &storage[3]);
  std::vector<std::vector<uint8_t>> buffers(
      IREE_ARRAYSIZE(storage),
      std::vector<uint8_t>(storage[0].info.pixel_length, 0x5a));
  buffers[3].pop_back();
  const loom_serve_media_image_input_t* inputs[IREE_ARRAYSIZE(storage)];
  iree_byte_span_t destinations[IREE_ARRAYSIZE(storage)];
  for (size_t i = 0; i < IREE_ARRAYSIZE(storage); ++i) {
    inputs[i] = &storage[i];
    destinations[i] = iree_make_byte_span(buffers[i].data(), buffers[i].size());
  }
  iree_status_t statuses[IREE_ARRAYSIZE(storage)];
  IREE_ASSERT_OK(loom_serve_media_image_decode_batch(
      IREE_ARRAYSIZE(storage), inputs, destinations, iree_allocator_system(),
      statuses));
  IREE_EXPECT_OK(statuses[0]);
  IREE_EXPECT_OK(statuses[1]);
  IREE_EXPECT_OK(statuses[2]);
  EXPECT_EQ(PixelDigest(buffers[0]), kMp4Frames[11]);
  EXPECT_EQ(PixelDigest(buffers[1]), kMp4Frames[3]);
  EXPECT_EQ(PixelDigest(buffers[2]), kMp4Frames[11]);
  IREE_EXPECT_STATUS_IS(IREE_STATUS_INVALID_ARGUMENT, statuses[3]);
  EXPECT_EQ(buffers[3], std::vector<uint8_t>(buffers[3].size(), 0x5a));
  for (auto& input : storage) {
    loom_serve_media_image_input_deinitialize(&input);
  }
}

TEST(ImageTest, KeepsContainersApartFromStillImages) {
  // A container is named by its format, never by a data URL.
  const std::string url = DataUrl("video/mp4", kMp4);
  loom_serve_media_image_info_t info;
  IREE_EXPECT_STATUS_IS(
      IREE_STATUS_INVALID_ARGUMENT,
      loom_serve_media_image_inspect(
          loom_serve_media_image_source_from_data_url(View(url)), &kLimits,
          iree_allocator_system(), &info));
  EXPECT_EQ(info.width, 0u);

  const std::string pam = DataUrl("image/x-portable-arbitrarymap", kPam);
  if (!Available(LOOM_SERVE_MEDIA_IMAGE_FORMAT_PAM, pam)) {
    return;
  }
  auto still = loom_serve_media_image_source_from_data_url(View(pam));
  loom_serve_media_video_info_t video;
  IREE_EXPECT_STATUS_IS(
      IREE_STATUS_INVALID_ARGUMENT,
      loom_serve_media_video_inspect(still, &kLimits, iree_allocator_system(),
                                     &video));
  EXPECT_EQ(video.frame_count, 0u);
  EXPECT_EQ(video.payload.width, 0u);
  still.frame = 1;
  IREE_EXPECT_STATUS_IS(
      IREE_STATUS_INVALID_ARGUMENT,
      loom_serve_media_image_inspect(still, &kLimits, iree_allocator_system(),
                                     &info));
  EXPECT_EQ(info.width, 0u);
}

TEST(ImageTest, RejectsDamagedContainerForEveryFrame) {
  if (!Mp4Available()) {
    return;
  }
  // The movie box follows the media data, so half a payload has no tables.
  std::string truncated = kMp4;
  truncated.resize(truncated.size() / 8 * 4);
  loom_serve_media_video_info_t video;
  IREE_EXPECT_STATUS_IS(
      IREE_STATUS_INVALID_ARGUMENT,
      loom_serve_media_video_inspect(Mp4Frame(0, View(truncated)), &kLimits,
                                     iree_allocator_system(), &video));
  EXPECT_EQ(video.frame_count, 0u);

  // The first sample opens the media data with the length of its first NAL
  // unit. A length beyond the sample passes structural inspection, so
  // realization owns the error and reports it for every frame of the payload.
  std::vector<uint8_t> compressed(iree_base64_decoded_size(IREE_SV(kMp4)));
  size_t written = 0;
  IREE_ASSERT_OK(iree_base64_decode(
      IREE_SV(kMp4), iree_make_byte_span(compressed.data(), compressed.size()),
      &written));
  compressed.resize(written);
  const uint8_t mdat_type[] = {'m', 'd', 'a', 't'};
  const auto mdat = std::search(compressed.begin(), compressed.end(),
                                std::begin(mdat_type), std::end(mdat_type));
  ASSERT_GE(compressed.end() - mdat, 8);
  std::fill(mdat + 4, mdat + 8, 0xff);
  std::string damaged(iree_base64_encoded_size(compressed.size()), '\0');
  IREE_ASSERT_OK(iree_base64_encode(
      iree_make_const_byte_span(compressed.data(), compressed.size()),
      iree_make_mutable_string_view(damaged.data(), damaged.size()), &written));
  damaged.resize(written);

  IREE_ASSERT_OK(loom_serve_media_video_inspect(
      Mp4Frame(0, View(damaged)), &kLimits, iree_allocator_system(), &video));
  loom_serve_media_image_input_t storage[2] = {};
  IREE_ASSERT_OK(loom_serve_media_image_input_initialize(
      Mp4Frame(0, View(damaged)), &kLimits, iree_allocator_system(),
      &storage[0]));
  loom_serve_media_image_info_t last;
  IREE_ASSERT_OK(loom_serve_media_video_frame_info(
      &video, video.frame_count - 1, &last));
  loom_serve_media_image_input_borrow(&storage[0], &last, &storage[1]);
  std::vector<uint8_t> pixels(storage[0].info.pixel_length * 2);
  const loom_serve_media_image_input_t* inputs[] = {&storage[0], &storage[1]};
  const iree_byte_span_t destinations[] = {
      iree_make_byte_span(pixels.data(), pixels.size() / 2),
      iree_make_byte_span(pixels.data() + pixels.size() / 2,
                          pixels.size() / 2)};
  iree_status_t statuses[2];
  IREE_ASSERT_OK(loom_serve_media_image_decode_batch(
      2, inputs, destinations, iree_allocator_system(), statuses));
  IREE_EXPECT_STATUS_IS(IREE_STATUS_INVALID_ARGUMENT, statuses[0]);
  IREE_EXPECT_STATUS_IS(IREE_STATUS_INVALID_ARGUMENT, statuses[1]);
  for (auto& input : storage) {
    loom_serve_media_image_input_deinitialize(&input);
  }
}

}  // namespace
