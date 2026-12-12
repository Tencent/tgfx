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

#pragma once

#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/MapDirection.h"
#include "tgfx/layers/LayerProperty.h"

namespace tgfx {
class Image;

/**
 * LayerFilter is the abstract base class for filters applied to a layer's rendered image, such as
 * blurs, shadows, color adjustments, or procedural overlays. A LayerFilter consumes the rendered
 * layer image and produces a new image. LayerFilters are mutable and can be changed at any time.
 */
class LayerFilter : public LayerProperty {
 public:
  /**
   * Applies this filter to the given input image at the specified scale factor.
   * @param input The source image to filter.
   * @param scale The scale factor to apply to scale-dependent filter parameters.
   * @param contentBounds The scaled logical layer content. Its origin is shifted by the offsets of
   * preceding filters, while input clipping and tiling do not move it.
   * @param inputOrigin The top-left corner of the filter chain's initial input image in the same
   * scaled layer coordinates. Filters that anchor to layer geometry map a stable layer-local anchor
   * with contentBounds and inputOrigin.
   * @param offset If non-null, receives the (x, y) translation of the filtered image relative to
   * the input image origin.
   * @return The filtered image, or nullptr on failure.
   */
  std::shared_ptr<Image> filterImage(std::shared_ptr<Image> input, float scale,
                                     const Rect& contentBounds, const Point& inputOrigin,
                                     Point* offset = nullptr);

  /**
   * Returns the bounds of the layer filter after applying it to the scaled layer bounds.
   * @param srcRect The scaled bounds of the layer content.
   * @param contentScale The scale factor of the layer bounds relative to its original size. Some
   * layer filters have size-related parameters that must be adjusted with this scale factor.
   * @param direction Forward computes the destination bounds produced by filtering a source rect.
   * Reverse computes the source rect needed to fill a destination rect (typically a clip rect).
   * @return The bounds of the layer filter.
   */
  virtual Rect filterBounds(const Rect& srcRect, float contentScale,
                            MapDirection direction = MapDirection::Forward);

  /**
   * Returns unrounded filter bounds for callers that rasterize after a later scale change.
   * Custom filters retain the historical rounded behavior unless they override this method.
   */
  virtual Rect filterBoundsExact(const Rect& srcRect, float contentScale,
                                 MapDirection direction = MapDirection::Forward);

 protected:
  enum class Type {
    LayerFilter,
    BlendFilter,
    BlurFilter,
    ColorMatrixFilter,
    DropShadowFilter,
    InnerShadowFilter,
    MonoNoiseFilter,
    DuoNoiseFilter,
    MultiNoiseFilter,
    TextureFilter
  };

  virtual Type type() const {
    return Type::LayerFilter;
  }

  /**
   * Subclasses must override this method to produce the filtered image. See filterImage() for
   * parameter semantics.
   */
  virtual std::shared_ptr<Image> onFilterImage(std::shared_ptr<Image> input, float scale,
                                               const Rect& contentBounds, const Point& inputOrigin,
                                               Point* offset) = 0;

  /**
   * Marks this filter as dirty and drops any cached state.
   */
  void invalidateFilter();

  /**
   * Called by invalidateFilter() to allow subclasses to drop their cached state.
   */
  virtual void onInvalidateFilter();

  friend class Types;
};
}  // namespace tgfx
