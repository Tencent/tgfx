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
#include "BufferImage.h"
#include "core/ImageSource.h"
#include "gpu/ProxyProvider.h"
#include "gpu/TPArgs.h"

namespace tgfx {
std::shared_ptr<Image> DecodedImage::MakeFrom(std::shared_ptr<ImageGenerator> generator,
                                              bool tryHardware, bool tryAsync, bool mipmapped,
                                              ISize logicalSize) {
  if (generator == nullptr) {
    return nullptr;
  }
  auto size = ISize::Make(generator->width(), generator->height());
  if (logicalSize.isEmpty()) {
    logicalSize = size;
  }
  auto alphaOnly = generator->isAlphaOnly();
  std::unique_ptr<DataSource<ImageBuffer>> source = nullptr;
  if (tryAsync) {
    source = ImageSource::MakeFrom(generator, tryHardware, true);
  } else {
    // ImageSource::MakeFrom() defers decoding to the first getData() call when async decoding is
    // disabled, while synchronous decoding must finish before this method returns.
    source = ImageSource::Wrap(generator->makeBuffer(tryHardware));
  }
  if (source == nullptr) {
    return nullptr;
  }
  auto colorSpace = generator->colorSpace();
  auto image = std::shared_ptr<DecodedImage>(
      new DecodedImage(size, logicalSize, alphaOnly, std::move(source), mipmapped, colorSpace));
  image->weakThis = image;
  return image;
}

DecodedImage::DecodedImage(ISize bufferSize, ISize logicalSize, bool alphaOnly,
                           std::shared_ptr<DataSource<ImageBuffer>> source, bool mipmapped,
                           std::shared_ptr<ColorSpace> colorSpace)
    : PixelImage(mipmapped), bufferSize(bufferSize), _width(logicalSize.width),
      _height(logicalSize.height), _alphaOnly(alphaOnly), source(std::move(source)),
      _colorSpace(std::move(colorSpace)) {
}

std::shared_ptr<TextureProxy> DecodedImage::lockTextureProxy(const TPArgs& args) const {
  return args.context->proxyProvider()->createTextureProxy(
      source, bufferSize.width, bufferSize.height, _alphaOnly, args.mipmapped);
}

std::shared_ptr<Image> DecodedImage::onMakeMipmapped(bool mipmapped) const {
  auto image = std::shared_ptr<DecodedImage>(new DecodedImage(
      bufferSize, ISize::Make(_width, _height), _alphaOnly, source, mipmapped, colorSpace()));
  image->weakThis = image;
  return image;
}

}  // namespace tgfx
