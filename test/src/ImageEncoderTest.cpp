/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>
#include "gtest/gtest.h"
#include "tgfx/core/ColorSpace.h"
#include "tgfx/core/ImageCodec.h"
#include "tgfx/core/ImageEncoder.h"
#include "tgfx/core/Pixmap.h"
#include "tgfx/core/WriteStream.h"

namespace tgfx {

namespace {
class RejectingStream final : public WriteStream {
 public:
  bool write(const void*, size_t) override {
    return false;
  }

  size_t bytesWritten() const override {
    return 0;
  }

  void flush() override {
  }
};

bool SupportsWholeImageEncoding(EncodedFormat format) {
  switch (format) {
#ifdef TGFX_USE_PNG_ENCODE
    case EncodedFormat::PNG:
      return true;
#endif
#ifdef TGFX_USE_JPEG_ENCODE
    case EncodedFormat::JPEG:
      return true;
#endif
#ifdef TGFX_USE_WEBP_ENCODE
    case EncodedFormat::WEBP:
      return true;
#endif
    default:
      return false;
  }
}

bool IsJpegSofMarker(uint8_t marker) {
  switch (marker) {
    case 0xC0:
    case 0xC1:
    case 0xC2:
    case 0xC3:
    case 0xC5:
    case 0xC6:
    case 0xC7:
    case 0xC9:
    case 0xCA:
    case 0xCB:
    case 0xCD:
    case 0xCE:
    case 0xCF:
      return true;
    default:
      return false;
  }
}

uint8_t JpegFirstComponentSampling(const std::shared_ptr<Data>& data) {
  if (data == nullptr || data->size() < 4) {
    return 0;
  }
  const auto* bytes = data->bytes();
  const auto size = data->size();
  size_t offset = 2;
  while (offset + 3 < size) {
    if (bytes[offset] != 0xFF) {
      return 0;
    }
    while (offset < size && bytes[offset] == 0xFF) {
      ++offset;
    }
    if (offset >= size) {
      return 0;
    }
    const auto marker = bytes[offset++];
    if (marker == 0xD8 || marker == 0xD9 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) {
      continue;
    }
    if (offset + 1 >= size) {
      return 0;
    }
    const auto segmentLength = (static_cast<size_t>(bytes[offset]) << 8) | bytes[offset + 1];
    if (segmentLength < 2 || offset + segmentLength > size) {
      return 0;
    }
    if (IsJpegSofMarker(marker)) {
      // SOF payload layout: precision(1), height(2), width(2), component count(1), then each
      // component's id(1) and sampling factor(1).
      if (segmentLength < 10 || bytes[offset + 7] == 0) {
        return 0;
      }
      return bytes[offset + 9];
    }
    offset += segmentLength;
  }
  return 0;
}
}  // namespace

TEST(ImageEncoderTest, StreamingAndWholeImageAgree) {
  for (auto format : {EncodedFormat::PNG, EncodedFormat::JPEG}) {
    auto alpha = format == EncodedFormat::PNG ? AlphaType::Premultiplied : AlphaType::Opaque;
    constexpr int width = 17;
    constexpr int height = 19;
    constexpr size_t rowBytes = 80;
    auto info =
        ImageInfo::Make(width, height, ColorType::BGRA_8888, alpha, rowBytes, ColorSpace::SRGB());
    std::array<uint8_t, rowBytes* height> pixels = {};
    for (int row = 0; row < height; ++row) {
      for (int column = 0; column < width; ++column) {
        auto* pixel = pixels.data() + static_cast<size_t>(row) * rowBytes + column * 4;
        pixel[0] = static_cast<uint8_t>(row);
        pixel[1] = static_cast<uint8_t>(column * 3);
        pixel[2] = static_cast<uint8_t>((row + column) * 2);
        pixel[3] = static_cast<uint8_t>(format == EncodedFormat::PNG ? 96 + row : 255);
      }
    }

    auto stream = MemoryWriteStream::Make();
    auto encoder = ImageEncoder::Make(stream, info, format, 90);
    ASSERT_NE(encoder, nullptr);
    ASSERT_TRUE(encoder->appendRows(Pixmap(info.makeWH(width, 7), pixels.data())));
    ASSERT_TRUE(
        encoder->appendRows(Pixmap(info.makeWH(width, height - 7), pixels.data() + 7 * rowBytes)));
    ASSERT_TRUE(encoder->finish());
    EXPECT_FALSE(encoder->finish());
    EXPECT_FALSE(encoder->appendRows(Pixmap(info, pixels.data())));

    auto streamed = ImageCodec::MakeFrom(stream->readData());
    auto whole = ImageCodec::MakeFrom(ImageCodec::Encode(Pixmap(info, pixels.data()), format, 90));
    ASSERT_NE(streamed, nullptr);
    ASSERT_NE(whole, nullptr);
    EXPECT_EQ(streamed->width(), width);
    EXPECT_EQ(streamed->height(), height);
    EXPECT_NE(streamed->colorSpace(), nullptr);

    auto decodeInfo = ImageInfo::Make(width, height, ColorType::RGBA_8888,
                                      AlphaType::Unpremultiplied, 0, ColorSpace::SRGB());
    std::vector<uint8_t> streamedPixels(decodeInfo.byteSize());
    std::vector<uint8_t> wholePixels(decodeInfo.byteSize());
    ASSERT_TRUE(streamed->readPixels(decodeInfo, streamedPixels.data()));
    ASSERT_TRUE(whole->readPixels(decodeInfo, wholePixels.data()));
    EXPECT_EQ(streamedPixels, wholePixels);
  }
}

#if defined(TGFX_USE_PNG_ENCODE) && defined(TGFX_USE_PNG_DECODE)
namespace {
constexpr int StreamWidth = 256;
constexpr int StreamHeight = 256;
constexpr int FirstBandRows = 200;
constexpr int SecondBandRows = StreamHeight - FirstBandRows;
constexpr size_t BandPadding = 16;

std::shared_ptr<Data> EncodeBanded(const ImageInfo& info, const uint8_t* pixels) {
  auto stream = MemoryWriteStream::Make();
  auto encoder = ImageEncoder::Make(stream, info, EncodedFormat::PNG);
  EXPECT_NE(encoder, nullptr);
  if (encoder == nullptr) {
    return std::shared_ptr<Data>{};
  }
  EXPECT_TRUE(encoder->appendRows(Pixmap(info.makeWH(StreamWidth, FirstBandRows), pixels)));
  const size_t rowBytes = static_cast<size_t>(StreamWidth) * 4 + BandPadding;
  std::vector<uint8_t> tail(rowBytes * SecondBandRows, 0xEE);
  const auto* second = pixels + static_cast<size_t>(FirstBandRows) * StreamWidth * 4;
  for (int row = 0; row < SecondBandRows; ++row) {
    std::memcpy(tail.data() + static_cast<size_t>(row) * rowBytes,
                second + static_cast<size_t>(row) * StreamWidth * 4,
                static_cast<size_t>(StreamWidth) * 4);
  }
  auto tailInfo = ImageInfo::Make(StreamWidth, SecondBandRows, info.colorType(), info.alphaType(),
                                  rowBytes, info.colorSpace());
  EXPECT_TRUE(encoder->appendRows(Pixmap(tailInfo, tail.data())));
  EXPECT_TRUE(encoder->finish());
  return stream->readData();
}
}  // namespace

TEST(ImageEncoderTest, PremultipliedRGBAStreamingMatchesUnpremultipliedReference) {
  // Cover every channel/alpha pair, including values that clamp after unpremultiplication.
  std::vector<uint8_t> source(static_cast<size_t>(StreamWidth) * StreamHeight * 4);
  for (int row = 0; row < StreamHeight; ++row) {
    for (int column = 0; column < StreamWidth; ++column) {
      auto* pixel = source.data() +
                    (static_cast<size_t>(row) * StreamWidth + static_cast<size_t>(column)) * 4;
      pixel[0] = static_cast<uint8_t>(row);
      pixel[1] = static_cast<uint8_t>(column);
      pixel[2] = static_cast<uint8_t>(255 - row);
      pixel[3] = static_cast<uint8_t>(column);
    }
  }

  const std::vector<std::shared_ptr<ColorSpace>> colorSpaces = {nullptr, ColorSpace::SRGB(),
                                                                ColorSpace::DisplayP3()};
  for (const auto& colorSpace : colorSpaces) {
    auto sourceInfo = ImageInfo::Make(StreamWidth, StreamHeight, ColorType::RGBA_8888,
                                      AlphaType::Premultiplied, 0, colorSpace);
    auto unpremulInfo = ImageInfo::Make(StreamWidth, StreamHeight, ColorType::RGBA_8888,
                                        AlphaType::Unpremultiplied, 0, colorSpace);
    std::vector<uint8_t> reference(unpremulInfo.byteSize());
    ASSERT_TRUE(Pixmap(sourceInfo, source.data()).readPixels(unpremulInfo, reference.data()));

    auto premultiplied = EncodeBanded(sourceInfo, source.data());
    auto unpremultiplied = EncodeBanded(unpremulInfo, reference.data());
    ASSERT_NE(premultiplied, nullptr);
    ASSERT_NE(unpremultiplied, nullptr);
    ASSERT_EQ(premultiplied->size(), unpremultiplied->size());
    EXPECT_EQ(std::memcmp(premultiplied->data(), unpremultiplied->data(), premultiplied->size()),
              0);

    auto codec = ImageCodec::MakeFrom(premultiplied);
    ASSERT_NE(codec, nullptr);
    std::vector<uint8_t> decoded(unpremulInfo.byteSize());
    ASSERT_TRUE(codec->readPixels(unpremulInfo, decoded.data()));
    EXPECT_EQ(decoded, reference);
  }
}
#endif

TEST(ImageEncoderTest, Accepts32768OnEitherAxis) {
  for (auto format : {EncodedFormat::PNG, EncodedFormat::JPEG}) {
    for (auto imageSize : {ISize::Make(16, 32768), ISize::Make(32768, 13)}) {
      auto info = ImageInfo::Make(imageSize.width, imageSize.height, ColorType::RGBA_8888,
                                  AlphaType::Opaque);
      auto bandInfo = ImageInfo::Make(imageSize.width, 15, ColorType::RGBA_8888, AlphaType::Opaque);
      std::vector<uint8_t> pixels(bandInfo.byteSize(), 255);
      auto stream = MemoryWriteStream::Make();
      auto encoder = ImageEncoder::Make(stream, info, format);
      ASSERT_NE(encoder, nullptr);
      for (int row = 0; row < imageSize.height; row += bandInfo.height()) {
        auto remaining = std::min(bandInfo.height(), imageSize.height - row);
        auto infoForBand = bandInfo.makeWH(imageSize.width, remaining);
        ASSERT_TRUE(encoder->appendRows(Pixmap(infoForBand, pixels.data())));
      }
      ASSERT_TRUE(encoder->finish());
      auto codec = ImageCodec::MakeFrom(stream->readData());
      ASSERT_NE(codec, nullptr);
      EXPECT_EQ(codec->width(), imageSize.width);
      EXPECT_EQ(codec->height(), imageSize.height);
    }
  }
}

TEST(ImageEncoderTest, RejectsInvalidInput) {
  constexpr int width = 4;
  constexpr int height = 4;
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Opaque);
  std::array<uint8_t, width* height* 4> pixels = {};

  auto stream = MemoryWriteStream::Make();
  EXPECT_EQ(ImageEncoder::Make(stream, info, EncodedFormat::WEBP), nullptr);
  auto premultiplied =
      ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied);
  EXPECT_EQ(ImageEncoder::Make(stream, premultiplied, EncodedFormat::JPEG), nullptr);

  auto encoder = ImageEncoder::Make(stream, info, EncodedFormat::PNG);
  ASSERT_NE(encoder, nullptr);
  auto narrow = ImageInfo::Make(width - 1, 1, ColorType::RGBA_8888, AlphaType::Opaque);
  EXPECT_FALSE(encoder->appendRows(Pixmap(narrow, pixels.data())));
  EXPECT_FALSE(encoder->finish());

  encoder = ImageEncoder::Make(stream, info, EncodedFormat::PNG);
  ASSERT_NE(encoder, nullptr);
  auto bandInfo = ImageInfo::Make(width, 3, ColorType::RGBA_8888, AlphaType::Opaque);
  ASSERT_TRUE(encoder->appendRows(Pixmap(bandInfo, pixels.data())));
  auto overflowInfo = ImageInfo::Make(width, 2, ColorType::RGBA_8888, AlphaType::Opaque);
  EXPECT_FALSE(encoder->appendRows(Pixmap(overflowInfo, pixels.data())));
  EXPECT_FALSE(encoder->finish());

  encoder = ImageEncoder::Make(stream, info, EncodedFormat::PNG);
  ASSERT_NE(encoder, nullptr);
  auto alphaMismatch = ImageInfo::Make(width, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  EXPECT_FALSE(encoder->appendRows(Pixmap(alphaMismatch, pixels.data())));
  EXPECT_FALSE(encoder->finish());
}

TEST(ImageEncoderTest, FailsOnIncompleteInputOrWriteError) {
  auto info = ImageInfo::Make(2, 2, ColorType::RGBA_8888, AlphaType::Opaque);
  std::array<uint8_t, 16> pixels = {};
  auto stream = MemoryWriteStream::Make();
  auto encoder = ImageEncoder::Make(stream, info, EncodedFormat::PNG);
  ASSERT_NE(encoder, nullptr);
  EXPECT_FALSE(encoder->finish());
  EXPECT_FALSE(encoder->appendRows(Pixmap(info, pixels.data())));

  auto rejectingStream = std::make_shared<RejectingStream>();
  EXPECT_EQ(ImageEncoder::Make(rejectingStream, info, EncodedFormat::PNG), nullptr);
  encoder = ImageEncoder::Make(rejectingStream, info, EncodedFormat::JPEG);
  ASSERT_NE(encoder, nullptr);
  ASSERT_TRUE(encoder->appendRows(Pixmap(info, pixels.data())));
  EXPECT_FALSE(encoder->finish());
}

TEST(ImageEncoderTest, WholeImageEntriesAgree) {
  constexpr int width = 13;
  constexpr int height = 11;
  constexpr size_t rowBytes = 60;
  std::array<uint8_t, rowBytes* height> pixels = {};
  for (size_t index = 0; index < pixels.size(); ++index) {
    pixels[index] = static_cast<uint8_t>(index * 37 + 11);
  }

  auto rgba = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Premultiplied,
                              rowBytes, ColorSpace::SRGB());
  auto bgra = ImageInfo::Make(width, height, ColorType::BGRA_8888, AlphaType::Opaque, rowBytes,
                              ColorSpace::SRGB());
  auto alpha =
      ImageInfo::Make(width, height, ColorType::ALPHA_8, AlphaType::Premultiplied, rowBytes);
  auto gray = ImageInfo::Make(width, height, ColorType::Gray_8, AlphaType::Opaque, rowBytes);

  struct Sample {
    ImageInfo info;
    EncodedFormat format;
    int quality;
  };
  const Sample samples[] = {
      {rgba, EncodedFormat::PNG, 100},  {rgba, EncodedFormat::JPEG, 80},
      {rgba, EncodedFormat::WEBP, 90},  {bgra, EncodedFormat::PNG, 100},
      {bgra, EncodedFormat::JPEG, 80},  {alpha, EncodedFormat::PNG, 100},
      {gray, EncodedFormat::JPEG, 100},
  };

  for (const auto& sample : samples) {
    SCOPED_TRACE(testing::Message()
                 << "Format " << static_cast<int>(sample.format) << ", color type "
                 << static_cast<int>(sample.info.colorType()));
    Pixmap pixmap(sample.info, pixels.data());
    auto preferred = ImageEncoder::Encode(pixmap, sample.format, sample.quality);
    auto compatible = ImageCodec::Encode(pixmap, sample.format, sample.quality);
    if (!SupportsWholeImageEncoding(sample.format)) {
      EXPECT_EQ(preferred, nullptr);
      EXPECT_EQ(compatible, nullptr);
      continue;
    }
    ASSERT_NE(preferred, nullptr);
    ASSERT_NE(compatible, nullptr);
    EXPECT_GT(preferred->size(), 0u);
    EXPECT_TRUE(std::equal(preferred->bytes(), preferred->bytes() + preferred->size(),
                           compatible->bytes(), compatible->bytes() + compatible->size()));
  }

  Pixmap emptyPixmap;
  EXPECT_EQ(ImageEncoder::Encode(emptyPixmap, EncodedFormat::PNG, 100), nullptr);
  EXPECT_EQ(ImageCodec::Encode(emptyPixmap, EncodedFormat::PNG, 100), nullptr);
}

TEST(ImageEncoderTest, JpegSamplingFollowsQuality) {
  if (!SupportsWholeImageEncoding(EncodedFormat::JPEG)) {
    GTEST_SKIP() << "JPEG encoding is disabled";
  }
  constexpr int width = 16;
  constexpr int height = 16;
  auto info = ImageInfo::Make(width, height, ColorType::RGBA_8888, AlphaType::Opaque);
  std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4);
  for (int row = 0; row < height; ++row) {
    for (int column = 0; column < width; ++column) {
      auto* pixel =
          pixels.data() +
          (static_cast<size_t>(row) * static_cast<size_t>(width) + static_cast<size_t>(column)) * 4;
      pixel[0] = static_cast<uint8_t>(column * 16);
      pixel[1] = static_cast<uint8_t>(row * 16);
      pixel[2] = 128;
      pixel[3] = 255;
    }
  }
  Pixmap pixmap(info, pixels.data());

  auto encoded100 = ImageEncoder::Encode(pixmap, EncodedFormat::JPEG, 100);
  auto compatible100 = ImageCodec::Encode(pixmap, EncodedFormat::JPEG, 100);
  ASSERT_NE(encoded100, nullptr);
  ASSERT_NE(compatible100, nullptr);
  EXPECT_EQ(JpegFirstComponentSampling(encoded100), 0x11);
  EXPECT_EQ(JpegFirstComponentSampling(compatible100), 0x11);
  ASSERT_EQ(encoded100->size(), compatible100->size());
  EXPECT_EQ(std::memcmp(encoded100->bytes(), compatible100->bytes(), encoded100->size()), 0);

  constexpr int lowerQualities[] = {99, 95, 80, 0};
  for (auto quality : lowerQualities) {
    SCOPED_TRACE(quality);
    auto encoded = ImageEncoder::Encode(pixmap, EncodedFormat::JPEG, quality);
    ASSERT_NE(encoded, nullptr);
    EXPECT_EQ(JpegFirstComponentSampling(encoded), 0x22);
  }
  auto encoded99 = ImageEncoder::Encode(pixmap, EncodedFormat::JPEG, 99);
  ASSERT_NE(encoded99, nullptr);
  EXPECT_FALSE(std::equal(encoded100->bytes(), encoded100->bytes() + encoded100->size(),
                          encoded99->bytes(), encoded99->bytes() + encoded99->size()));

  struct StreamingCase {
    int quality;
    uint8_t sampling;
  };
  constexpr StreamingCase streamingCases[] = {{100, 0x11}, {99, 0x22}};
  for (const auto& streamingCase : streamingCases) {
    SCOPED_TRACE(streamingCase.quality);
    auto stream = MemoryWriteStream::Make();
    auto encoder = ImageEncoder::Make(stream, info, EncodedFormat::JPEG, streamingCase.quality);
    ASSERT_NE(encoder, nullptr);
    ASSERT_TRUE(encoder->appendRows(pixmap));
    ASSERT_TRUE(encoder->finish());
    auto streamed = stream->readData();
    ASSERT_NE(streamed, nullptr);
    EXPECT_EQ(JpegFirstComponentSampling(streamed), streamingCase.sampling);
  }

  Pixmap emptyPixmap;
  EXPECT_EQ(ImageEncoder::Encode(emptyPixmap, EncodedFormat::JPEG, 100), nullptr);
  EXPECT_EQ(ImageCodec::Encode(emptyPixmap, EncodedFormat::JPEG, 100), nullptr);

  struct QualityPair {
    int outOfRange;
    int boundary;
    uint8_t sampling;
  };
  constexpr QualityPair qualities[] = {{-5, 0, 0x22}, {200, 100, 0x11}};
  for (const auto& quality : qualities) {
    SCOPED_TRACE(quality.outOfRange);
    auto clamped = ImageEncoder::Encode(pixmap, EncodedFormat::JPEG, quality.outOfRange);
    auto boundary = ImageEncoder::Encode(pixmap, EncodedFormat::JPEG, quality.boundary);
    ASSERT_NE(clamped, nullptr);
    ASSERT_NE(boundary, nullptr);
    ASSERT_GT(boundary->size(), 0u);
    EXPECT_EQ(JpegFirstComponentSampling(boundary), quality.sampling);
    ASSERT_EQ(clamped->size(), boundary->size());
    EXPECT_EQ(std::memcmp(clamped->bytes(), boundary->bytes(), boundary->size()), 0);
  }

  for (auto format : {EncodedFormat::PNG, EncodedFormat::WEBP}) {
    SCOPED_TRACE(static_cast<int>(format));
    auto preferred = ImageEncoder::Encode(pixmap, format, 100);
    auto compatible = ImageCodec::Encode(pixmap, format, 100);
    if (!SupportsWholeImageEncoding(format)) {
      EXPECT_EQ(preferred, nullptr);
      EXPECT_EQ(compatible, nullptr);
      continue;
    }
    ASSERT_NE(preferred, nullptr);
    ASSERT_NE(compatible, nullptr);
    EXPECT_GT(preferred->size(), 0u);
    ASSERT_EQ(preferred->size(), compatible->size());
    EXPECT_EQ(std::memcmp(preferred->bytes(), compatible->bytes(), preferred->size()), 0);
  }
}

TEST(ImageEncoderTest, WholeImageClampsQuality) {
  if (!SupportsWholeImageEncoding(EncodedFormat::WEBP)) {
    GTEST_SKIP() << "WebP encoding is disabled";
  }
  const std::array<uint8_t, 16> pixels = {
      255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255,
  };
  auto info = ImageInfo::Make(2, 2, ColorType::RGBA_8888, AlphaType::Opaque);
  Pixmap pixmap(info, pixels.data());
  struct QualityPair {
    int outOfRange;
    int boundary;
  };
  constexpr QualityPair qualities[] = {{-5, 0}, {150, 100}};
  for (auto quality : qualities) {
    SCOPED_TRACE(quality.outOfRange);
    auto clamped = ImageEncoder::Encode(pixmap, EncodedFormat::WEBP, quality.outOfRange);
    auto boundary = ImageEncoder::Encode(pixmap, EncodedFormat::WEBP, quality.boundary);
    ASSERT_NE(clamped, nullptr);
    ASSERT_NE(boundary, nullptr);
    EXPECT_GT(boundary->size(), 0u);
    EXPECT_TRUE(std::equal(clamped->bytes(), clamped->bytes() + clamped->size(), boundary->bytes(),
                           boundary->bytes() + boundary->size()));
  }
}

}  // namespace tgfx
