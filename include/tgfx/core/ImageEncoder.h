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

#pragma once

#include <memory>
#include "tgfx/core/EncodedFormat.h"
#include "tgfx/core/ImageInfo.h"

namespace tgfx {

class Data;
class Pixmap;
class ScanlineEncoder;
class WriteStream;

/**
 * Chroma subsampling used when encoding JPEG images. Default420 keeps libjpeg's default 2x2
 * subsampling; Full444 keeps full chroma resolution, matching the highest JPEG quality tier.
 */
enum class JpegChromaSubsampling { Default420 = 0, Full444 = 1 };

/**
 * Encodes complete images or streams a file from consecutive, full-width bands in top-to-bottom
 * order. The streaming encoder does not retain the supplied pixels. Serialize calls on each
 * streaming encoder instance.
 */
class ImageEncoder {
 public:
  /**
   * Encodes an entire Pixmap into a binary image format. This is the preferred entry for encoding
   * a complete image; use Make() for streaming large images band by band. Returns nullptr if the
   * pixmap is empty, the format is unsupported or disabled in the current build, or encoding
   * fails.
   * @param pixmap The pixels to encode.
   * @param format One of: EncodedFormat::JPEG, EncodedFormat::PNG, EncodedFormat::WEBP.
   * @param quality A platform and format specific metric trading off size and encoding error.
   * Values outside 0-100 are clamped. When used, quality equaling 100 encodes with the least
   * error. quality may be ignored by the encoder.
   * @return The encoded data, or nullptr if encoding fails.
   */
  static std::shared_ptr<Data> Encode(const Pixmap& pixmap, EncodedFormat format, int quality);

  /**
   * Encodes an entire Pixmap as a JPEG image with explicit chroma subsampling. Returns nullptr if
   * the pixmap is empty, JPEG encoding is disabled in the current build, or encoding fails.
   * @param pixmap The pixels to encode.
   * @param quality JPEG quality; values outside 0-100 are clamped.
   * @param sampling Chroma subsampling: Default420 encodes 4:2:0 and Full444 encodes 4:4:4.
   * @return The encoded data, or nullptr if encoding fails.
   */
  static std::shared_ptr<Data> EncodeJpeg(
      const Pixmap& pixmap, int quality,
      JpegChromaSubsampling sampling = JpegChromaSubsampling::Default420);

  /**
   * Creates a streaming encoder for the specified image. Returns nullptr for invalid input, a
   * format unsupported by the current build, or initialization failure. A failed encode can leave
   * partial data in the destination.
   * @param destination The stream that receives the encoded file.
   * @param imageInfo The dimensions and pixel format of the complete image. Accepts RGBA_8888 or
   * BGRA_8888. Composite transparent pixels before supplying opaque input for JPEG.
   * @param format The output format. Streaming support is available for PNG and JPEG when enabled
   * in the current build.
   * @param quality JPEG quality, clamped to the range 0–100. PNG ignores this parameter.
   */
  static std::unique_ptr<ImageEncoder> Make(std::shared_ptr<WriteStream> destination,
                                            const ImageInfo& imageInfo, EncodedFormat format,
                                            int quality = 100);

  ~ImageEncoder();
  ImageEncoder(const ImageEncoder&) = delete;
  ImageEncoder& operator=(const ImageEncoder&) = delete;

  /**
   * Appends rows with the same width, color type, alpha type and color space as imageInfo.
   * A band can have a different row stride from imageInfo. Returns false for an empty or
   * mismatched band, an excess of rows, or an encoding or write failure. After any failure, all
   * subsequent calls return false.
   */
  bool appendRows(const Pixmap& band);

  /**
   * Finalizes the file. Returns false if input is incomplete, the encoder has already ended, or
   * finalization fails. This call ends encoding regardless of the result. Does not flush the
   * destination.
   */
  bool finish();

 private:
  ImageEncoder(std::shared_ptr<WriteStream> destination, const ImageInfo& info,
               std::unique_ptr<ScanlineEncoder> encoder);

  std::shared_ptr<WriteStream> stream;
  ImageInfo info;
  std::unique_ptr<ScanlineEncoder> encoder;
  int rows = 0;
};

}  // namespace tgfx
