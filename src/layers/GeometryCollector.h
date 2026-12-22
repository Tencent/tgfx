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

#include <optional>
#include "tgfx/core/Path.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/layers/StrokeAlign.h"
#include "tgfx/layers/layerstyles/StyledShape.h"

namespace tgfx {

/**
 * Collects the base geometry of a layer's own content independently of how its paint is stroked.
 * The optical shape is the single outline the content's geometry is built on, while the coverage
 * raster still records every fill and stroke expansion; image shaders affect coverage alpha but do
 * not change the base outline. Content whose geometry cannot be resolved to one outline rejects the
 * collection so callers keep the raster fallback.
 */
class GeometryCollector {
 public:
  void addShape(Path basePath, const Matrix& matrix, const Stroke* stroke, StrokeAlign strokeAlign,
                const std::shared_ptr<Shader>& shader) {
    if (rejected) {
      return;
    }
    if (basePath.isEmpty() || basePath.isInverseFillType()) {
      reject();
      return;
    }
    if (shader != nullptr && shader->isAImage()) {
      hasImageShader = true;
    }
    basePath.transform(matrix);
    if (basePath.isEmpty() || basePath.isInverseFillType()) {
      reject();
      return;
    }
    if (hasOpticalPath && !PathsEquivalent(basePath, opticalPath)) {
      reject();
      return;
    }
    opticalPath = std::move(basePath);
    hasOpticalPath = true;
    if (stroke == nullptr) {
      hasFill = true;
    } else if (strokeAlign != StrokeAlign::Inside) {
      hasExtendingStroke = true;
    }
  }

  void reject() {
    rejected = true;
  }

  std::optional<StyledShape> getOpticalShape() const {
    if (!hasUsableOpticalShape()) {
      return std::nullopt;
    }
    auto shape = Shape::MakeFrom(opticalPath);
    if (shape == nullptr) {
      return std::nullopt;
    }
    return StyledShape::Make(std::move(shape), StyledShapeType::Fill, 0.0f, StrokeAlign::Center);
  }

  bool coverageDiffersFromOptical() const {
    if (!hasUsableOpticalShape()) {
      return false;
    }
    return hasImageShader || !(hasFill && !hasExtendingStroke);
  }

 private:
  // A stroke-only open path has no filled area to build an optical field from; filling its path
  // would be empty for a line or would describe an implicit closed region that was never painted.
  bool hasUsableOpticalShape() const {
    if (rejected || !hasOpticalPath) {
      return false;
    }
    if (hasFill) {
      return true;
    }
    return !HasOpenContour(opticalPath) && !opticalPath.isLine();
  }

  static bool HasOpenContour(const Path& path) {
    auto hasContour = false;
    auto closed = true;
    for (const auto& segment : path) {
      if (segment.verb == PathVerb::Move) {
        if (hasContour && !closed) {
          return true;
        }
        hasContour = true;
        closed = false;
      } else if (segment.verb == PathVerb::Close) {
        closed = true;
      } else if (segment.verb == PathVerb::Done) {
        break;
      }
    }
    return hasContour && !closed;
  }

  static bool PathsEquivalent(const Path& first, const Path& second) {
    if (first == second) {
      return true;
    }
    if (first.getFillType() != second.getFillType() || first.getBounds() != second.getBounds()) {
      return false;
    }
    auto outside = first;
    outside.addPath(second, PathOp::Difference);
    if (!outside.isEmpty()) {
      return false;
    }
    outside = second;
    outside.addPath(first, PathOp::Difference);
    return outside.isEmpty();
  }

  bool rejected = false;
  Path opticalPath = {};
  bool hasOpticalPath = false;
  bool hasFill = false;
  bool hasExtendingStroke = false;
  bool hasImageShader = false;
};

}  // namespace tgfx
