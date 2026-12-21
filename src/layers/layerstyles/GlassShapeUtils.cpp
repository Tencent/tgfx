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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "layers/layerstyles/GlassShapeUtils.h"

namespace tgfx {

GlassShapeInfo DetectGlassShape(const LayerStyleInput& input) {
  GlassShapeInfo info;
  // The SDF path needs an exact outline of the sampled recording, and only the geometry readback
  // provides one: the shared content and the contour fallback describe no single outline.
  if (input.content == nullptr || input.content->type() != StyleInputSource::Type::Geometry) {
    return info;
  }
  const auto& optShape = static_cast<const GeometryInputSource*>(input.content.get())->shape();
  if (!optShape.has_value()) {
    return info;
  }
  if (optShape->shape == nullptr) {
    return info;
  }
  auto path = optShape->shape->getPath();
  info.shapePath = path;
  info.hasPath = true;
  Rect rect = {};
  if (path.isRect(&rect)) {
    info.type = GlassShapeType::RoundedRect;
    info.cornerRadius = 0.0f;
    info.shapeRRect = RRect::MakeRect(rect);
    return info;
  }
  if (path.isOval(&rect)) {
    info.type = GlassShapeType::Ellipse;
    info.shapeRRect = RRect::MakeOval(rect);
    return info;
  }
  RRect rRect = {};
  if (path.isRRect(&rRect) && rRect.smoothness() == 0.0f &&
      rRect.type() == RRect::Type::SimpleCircular) {
    // The recorded type selects the SDF path. The reconstructed radius is only a drawing parameter,
    // so a few ULPs of drift cannot switch a simple circular rounded rect to AlphaMask. Elliptical,
    // complex, and smooth RRects stay on the AlphaMask fallback.
    info.type = GlassShapeType::RoundedRect;
    info.cornerRadius = rRect.radii()[0].x;
    info.shapeRRect = rRect;
  }
  return info;
}

}  // namespace tgfx
