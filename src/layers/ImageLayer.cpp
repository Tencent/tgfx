/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include "tgfx/layers/ImageLayer.h"
#include "layers/TilePerformanceLog.h"

namespace tgfx {
std::shared_ptr<ImageLayer> ImageLayer::Make() {
  return std::shared_ptr<ImageLayer>(new ImageLayer());
}

void ImageLayer::setSampling(const SamplingOptions& value) {
  if (_sampling == value) {
    return;
  }
  _sampling = value;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "imageSampling");
  invalidateContent();
}

void ImageLayer::setImage(std::shared_ptr<Image> value) {
  if (_image == value) {
    return;
  }
  auto oldWidth = _image != nullptr ? _image->width() : 0;
  auto oldHeight = _image != nullptr ? _image->height() : 0;
  _image = std::move(value);
  TilePerformanceLog::LogImageUpdate(name().c_str(), oldWidth, oldHeight,
                                     _image != nullptr ? _image->width() : 0,
                                     _image != nullptr ? _image->height() : 0);
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "imageLayer");
  invalidateContent();
}

void ImageLayer::onUpdateContent(LayerRecorder* recorder) {
  if (!_image) {
    return;
  }
  auto rect = Rect::MakeWH(_image->width(), _image->height());
  auto shader = Shader::MakeImageShader(_image, TileMode::Clamp, TileMode::Clamp, _sampling);
  LayerPaint paint = LayerPaint(std::move(shader));
  recorder->addRect(rect, &paint);
}
}  // namespace tgfx
