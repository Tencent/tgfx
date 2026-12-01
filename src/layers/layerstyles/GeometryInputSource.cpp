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

#include <memory>
#include <utility>
#include "layers/GeometryShapeContext.h"
#include "layers/LayerStyleSource.h"
#include "tgfx/core/ColorSpace.h"
#include "tgfx/core/Picture.h"
#include "tgfx/layers/layerstyles/LayerStyleInput.h"

namespace tgfx {

std::shared_ptr<GeometryInputSource> GeometryInputSource::Make(
    std::shared_ptr<Picture> picture, float contentScale, std::shared_ptr<ColorSpace> colorSpace) {
  if (picture == nullptr) {
    return nullptr;
  }
  auto shape = GeometryShapeContext::Extract(picture, contentScale);
  auto rasterBounds = picture->getBounds();
  if (shape.has_value() && shape->shape != nullptr) {
    rasterBounds = shape->getBounds();
    rasterBounds.scale(contentScale, contentScale);
  }
  if (rasterBounds.isEmpty()) {
    return nullptr;
  }
  return std::shared_ptr<GeometryInputSource>(new GeometryInputSource(
      picture, nullptr, rasterBounds, contentScale, std::move(colorSpace), std::move(shape)));
}

std::shared_ptr<StyleInputSource> GeometryInputSource::makeRasterized() const {
  auto currentImage = image();
  if (currentImage == nullptr) {
    return nullptr;
  }
  return std::shared_ptr<StyleInputSource>(
      new GeometryInputSource(picture(), currentImage->makeRasterized(), rasterBounds(),
                              contentScale(), colorSpace(), shape()));
}

std::optional<Rect> GeometryInputSource::computeTightBounds() const {
  if (shape().has_value() && shape()->shape != nullptr) {
    auto bounds = shape()->getBounds();
    bounds.scale(contentScale(), contentScale());
    bounds.offset(-imageOffset().x, -imageOffset().y);
    return bounds;
  }
  return StyleInputSource::computeTightBounds();
}

}  // namespace tgfx
