/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "BufferImage.h"
#include <algorithm>
#include "core/PixelBuffer.h"
#include "core/PixelBufferCodec.h"
#include "core/ScaledImageGenerator.h"
#include "core/images/CodecImage.h"
#include "core/utils/NextCacheScaleLevel.h"
#include "gpu/ProxyProvider.h"
#include "gpu/TPArgs.h"

namespace tgfx {
std::shared_ptr<Image> Image::MakeFrom(std::shared_ptr<ImageBuffer> buffer) {
  if (buffer == nullptr) {
    return nullptr;
  }
  std::shared_ptr<Image> image = std::make_shared<BufferImage>(std::move(buffer), false);
  image->weakThis = image;
  return image->makeRasterized();
}

BufferImage::BufferImage(std::shared_ptr<ImageBuffer> buffer, bool mipmapped)
    : PixelImage(mipmapped), imageBuffer(std::move(buffer)) {
}

float BufferImage::getRasterizedScale(float drawScale) const {
  if (imageBuffer->isPixelBuffer()) {
    return NextCacheScaleLevel(drawScale);
  }
  return 1.0f;
}

ISize BufferImage::getRasterizedSize(float scale) const {
  if (imageBuffer->isPixelBuffer()) {
    auto codec = PixelBufferCodec::Make(std::static_pointer_cast<PixelBuffer>(imageBuffer));
    auto [scaleWidth, scaleHeight] = codec->getScaledDimensions(scale);
    // Rounding at a small scale can reduce a nonempty image's shorter edge to zero.
    scaleWidth = std::max(1, scaleWidth);
    scaleHeight = std::max(1, scaleHeight);
    if (scaleWidth < imageBuffer->width() && scaleHeight < imageBuffer->height()) {
      return ISize::Make(scaleWidth, scaleHeight);
    }
  }
  return ISize::Make(imageBuffer->width(), imageBuffer->height());
}

std::shared_ptr<TextureProxy> BufferImage::lockTextureProxy(const TPArgs& args) const {
  if (imageBuffer->isPixelBuffer()) {
    auto size = getRasterizedSize(args.drawScale);
    if (size.width < imageBuffer->width() && size.height < imageBuffer->height()) {
      auto codec = PixelBufferCodec::Make(std::static_pointer_cast<PixelBuffer>(imageBuffer));
      auto generator = ScaledImageGenerator::MakeFrom(codec, size.width, size.height);
      return args.context->proxyProvider()->createTextureProxy(generator, args.mipmapped,
                                                               args.renderFlags);
    }
  }
  return args.context->proxyProvider()->createTextureProxy(imageBuffer, args.mipmapped);
}

std::shared_ptr<Image> BufferImage::onMakeMipmapped(bool mipmapped) const {
  auto image = std::make_shared<BufferImage>(imageBuffer, mipmapped);
  image->weakThis = image;
  return image;
}

std::shared_ptr<Image> BufferImage::onMakeScaled(int newWidth, int newHeight,
                                                 const SamplingOptions& sampling) const {
  if (imageBuffer->isPixelBuffer() && newWidth < imageBuffer->width() &&
      newHeight < imageBuffer->height()) {
    auto codec = PixelBufferCodec::Make(std::static_pointer_cast<PixelBuffer>(imageBuffer));
    auto image = std::make_shared<CodecImage>(std::move(codec), newWidth, newHeight, mipmapped);
    image->weakThis = image;
    return image;
  }
  return PixelImage::onMakeScaled(newWidth, newHeight, sampling);
}

}  // namespace tgfx
