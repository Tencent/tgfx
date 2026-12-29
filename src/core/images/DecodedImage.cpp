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

#include "DecodedImage.h"
#include "core/ImageSource.h"
#include "core/ScaledImageGenerator.h"
#include "gpu/ProxyProvider.h"
#include "gpu/TPArgs.h"

namespace tgfx {
std::shared_ptr<Image> DecodedImage::MakeFrom(std::shared_ptr<ImageGenerator> generator,
                                              DecodeMode mode, bool mipmapped, ISize logicalSize) {
  if (generator == nullptr) {
    return nullptr;
  }
  auto size = ISize::Make(generator->width(), generator->height());
  if (logicalSize.isEmpty()) {
    logicalSize = size;
  }
#ifdef __EMSCRIPTEN__
  // NativeCodec normally wraps the JS image for direct upload. Reading through the codec
  // also at full size snapshots its pixels before the caller can change the source.
  bool native = generator->isImageCodec() && !generator->asyncSupport();
  if (native && mode == DecodeMode::Sync) {
    generator = ScaledImageGenerator::MakeFrom(std::static_pointer_cast<ImageCodec>(generator),
                                               size.width, size.height);
  }
#endif
  auto alphaOnly = generator->isAlphaOnly();
  auto planeCount = generator->planeCount();
  auto source = mode == DecodeMode::Sync ? ImageSource::MakeFromSync(generator)
                                         : ImageSource::MakeFrom(generator);
  if (source == nullptr) {
    return nullptr;
  }
  auto colorSpace = generator->colorSpace();
  auto image = std::shared_ptr<DecodedImage>(new DecodedImage(
      size, logicalSize, alphaOnly, planeCount, std::move(source), mipmapped, colorSpace));
#ifdef __EMSCRIPTEN__
  if (native && mode == DecodeMode::Async) {
    image->nativeCodec = std::move(generator);
  }
#endif
  image->weakThis = image;
  return image;
}

DecodedImage::DecodedImage(ISize bufferSize, ISize logicalSize, bool alphaOnly, size_t planeCount,
                           std::shared_ptr<DataSource<ImageBuffer>> source, bool mipmapped,
                           std::shared_ptr<ColorSpace> colorSpace)
    : PixelImage(mipmapped), bufferSize(bufferSize), _width(logicalSize.width),
      _height(logicalSize.height), _alphaOnly(alphaOnly), _planeCount(planeCount),
      source(std::move(source)), _colorSpace(std::move(colorSpace)) {
}

std::shared_ptr<Image> DecodedImage::onPrepareDecoded(Context*, DecodeMode mode) const {
  if (mode == DecodeMode::Async) {
    return nullptr;
  }
#ifdef __EMSCRIPTEN__
  if (nativeCodec) {
    return MakeFrom(nativeCodec, mode, mipmapped, ISize::Make(_width, _height));
  }
#endif
  // AsyncDataSource waits for the existing task. Without threads the source is deferred,
  // so keep the result in a wrapper to avoid decoding again at upload time.
  auto ready = ImageSource::Wrap(source->getData());
  if (!ready) {
    return nullptr;
  }
  auto image = std::shared_ptr<DecodedImage>(
      new DecodedImage(bufferSize, ISize::Make(_width, _height), _alphaOnly, _planeCount,
                       std::move(ready), mipmapped, colorSpace()));
  image->weakThis = image;
  return image;
}

std::shared_ptr<TextureProxy> DecodedImage::lockTextureProxy(const TPArgs& args) const {
  return args.context->proxyProvider()->createTextureProxy(
      source, bufferSize.width, bufferSize.height, _alphaOnly, args.mipmapped, _planeCount);
}

std::shared_ptr<Image> DecodedImage::onMakeMipmapped(bool mipmapped) const {
  auto image = std::shared_ptr<DecodedImage>(
      new DecodedImage(bufferSize, ISize::Make(_width, _height), _alphaOnly, _planeCount, source,
                       mipmapped, colorSpace()));
#ifdef __EMSCRIPTEN__
  image->nativeCodec = nativeCodec;
#endif
  image->weakThis = image;
  return image;
}

}  // namespace tgfx
