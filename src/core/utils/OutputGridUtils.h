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
#include "core/utils/MathExtra.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"

namespace tgfx {

struct OutputGridDraw {
  std::shared_ptr<Image> image = nullptr;
  Rect srcRect = {};
  Rect dstRect = {};
};

/**
 * Resolves an image draw whose filter chain must be evaluated on the output pixel grid before it
 * is linearly sampled. deviceClip is the final clip in device space, including the target bounds
 * when available; nullopt falls back to the image bounds. An empty dstRect means draw image with
 * the original matrix and brush. Returns nullopt if nothing is visible.
 */
inline std::optional<OutputGridDraw> PrepareOutputGridDraw(const std::shared_ptr<Image>& image,
                                                           const Matrix& matrix,
                                                           const std::optional<Rect>& deviceClip) {
  const bool preservesGrid =
      matrix.rectStaysRect() && IsInteger(matrix.getTranslateX()) &&
      IsInteger(matrix.getTranslateY()) &&
      (matrix.getScaleX() == 0
           ? std::abs(matrix.getSkewX()) == 1 && std::abs(matrix.getSkewY()) == 1
           : std::abs(matrix.getScaleX()) == 1 && std::abs(matrix.getScaleY()) == 1);
  if (preservesGrid) {
    return OutputGridDraw{image, {}, {}};
  }

  auto imageBounds =
      Rect::MakeWH(static_cast<float>(image->width()), static_cast<float>(image->height()));
  auto visible = imageBounds;
  if (deviceClip.has_value()) {
    if (deviceClip->isEmpty()) {
      return std::nullopt;
    }
    Matrix inverse = {};
    if (!matrix.invert(&inverse)) {
      return std::nullopt;
    }
    visible = *deviceClip;
    inverse.mapRect(&visible);
    visible.roundOut();
    if (!visible.intersect(imageBounds)) {
      return std::nullopt;
    }
  }
  auto support = visible.makeOutset(1, 1);
  if (!support.intersect(imageBounds)) {
    return std::nullopt;
  }
  auto subset = image->makeSubset(support);
  if (subset == nullptr) {
    return std::nullopt;
  }
  auto materialized = subset->makeRasterized();
  if (visible == imageBounds) {
    return OutputGridDraw{std::move(materialized), {}, {}};
  }
  auto srcRect = visible;
  srcRect.offset(-support.x(), -support.y());
  return OutputGridDraw{std::move(materialized), srcRect, visible};
}

}  // namespace tgfx
