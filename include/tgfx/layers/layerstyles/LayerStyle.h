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

#include "tgfx/core/Canvas.h"
#include "tgfx/layers/LayerProperty.h"
#include "tgfx/layers/layerstyles/LayerStyleInput.h"

namespace tgfx {

/**
 * The position of the layerStyle.
 */
enum class LayerStylePosition {
  /**
   * The layerStyle is drawn above the layer content.
   */
  Above,
  /**
   * The layerStyle is drawn below the layer content.
   */
  Below
};

enum class LayerStyleExtraSourceType : uint32_t {
  /**
   * The layerStyle requires no extra source.
   */
  None = 0,
  /**
   * The layerStyle requires the layer contour to be drawn: the shared contour of the layer and its
   * descendants. It includes shapes filled or stroked with a fully transparent paint, but leaves
   * out geometries added without a paint.
   */
  Contour = 1 << 0,
  /**
   * The layerStyle requires the background content.
   */
  Background = 1 << 1
};

/**
 * Declares which content a layerStyle prefers. The preference is not guaranteed: a Geometry style
 * whose layer has no geometry of its own receives the subtree contour instead, which does include
 * the descendants. LayerStyleInput::content reports what the style actually receives.
 */
enum class LayerStyleContentSource {
  /**
   * The content the layer renders: its own content plus its descendants (the default).
   */
  All,
  /**
   * The outlines of the layer's own shapes, including ones filled or stroked with a transparent
   * paint or added with no paint at all, and hit-testable even where no paint captured them.
   * Descendants never contribute; a layer without own geometry falls back to the subtree contour.
   */
  Geometry
};

enum class LayerStyleType {
  LayerStyle,
  BackgroundBlur,
  DropShadow,
  InnerShadow,
  MonoNoise,
  DuoNoise,
  MultiNoise,
  Glass
};

/**
 * LayerStyle is used to change the appearance of a layer. Unlike LayerFilter, it does not create a
 * new offscreen image to replace the original layer content. Instead, it adds visual elements
 * either below or above the layer content, blending directly with all existing content on the
 * canvas. LayerStyles are mutable and can be changed at any time.
 *
 * Layer styles may use the following source images:
 *
 * 1. **Content** (opaque layer content): Renders geometries with normal fills, then converts all
 *    semi-transparent pixels to fully opaque (fully transparent pixels are preserved).
 *
 * 2. **Contour** (layer contour): Similar to Content, but it also includes shapes filled or stroked
 *    with a fully transparent paint, and it replaces gradient fills with solid color fills (ignoring
 *    local transparency in gradients). It leaves out geometries added without a paint; only
 *    LayerStyleContentSource::Geometry covers those.
 *
 * 3. **Background** (layer background): The normally rendered content below the current layer.
 *
 * A layerStyle may declare LayerStyleContentSource::Geometry instead: it then consumes the layer's
 * geometry in place of the content above, as described by LayerStyleContentSource::Geometry.
 */
class LayerStyle : public LayerProperty {
 public:
  virtual LayerStyleType Type() const {
    return LayerStyleType::LayerStyle;
  };

  /**
   * The blend mode used to composite the layer style with the existing content on the canvas.
   */
  BlendMode blendMode() const {
    return _blendMode;
  }

  /**
   * Set the blend mode of the layer style.
   */
  void setBlendMode(BlendMode blendMode);

  /**
   * Returns the position of the layerStyle, either above or below the layer content.
   */
  virtual LayerStylePosition position() const = 0;

  /**
   * Returns the bounds of the layer style after applying it to the scaled layer bounds.
   * @param srcRect The scaled bounds of the layer content.
   * @param contentScale The scale factor of the layer bounds relative to its original size.
   * Some layerStyles have size-related parameters that must be adjusted with this scale factor.
   * @return The bounds of the layer style.
   */
  virtual Rect filterBounds(const Rect& srcRect, float contentScale) = 0;

  /**
   * Returns the complete background bounds affected by this layer style, used for background
   * capture and dirty region expansion.
   * @param srcRect The scaled bounds of the background content.
   * @param contentScale The scale factor of the background bounds relative to its original size.
   * Some layerStyles have size-related parameters that must be adjusted with this scale factor.
   * @return The complete bounds of the background content required by this style.
   */
  Rect filterBackground(const Rect& srcRect, float contentScale);

  /**
   * Whether to exclude child effects when generating the source images for this layer style.
   * If true, child layer styles and filters are not included in the content, contour, or
   * background images used by this layer style. This option only affects the source images of
   * this layer style, not the layer itself. The default value is false.
   */
  bool excludeChildEffects() const {
    return _excludeChildEffects;
  }

  /**
   * Sets whether to exclude child effects when generating the source images for this layer style.
   */
  void setExcludeChildEffects(bool value);

  /**
   * Returns flags for the extra sources required by the layer style.
   * Default is LayerStyleExtraSourceType::None.
   */
  virtual uint32_t extraSourceType() const {
    return static_cast<uint32_t>(LayerStyleExtraSourceType::None);
  }

  /**
   * Returns where this layer style takes its content from.
   * Default is LayerStyleContentSource::All.
   */
  virtual LayerStyleContentSource contentSource() const {
    return LayerStyleContentSource::All;
  }

  /**
   * Returns whether the style is painted only inside the layer's content, so content that covers the
   * whole input hides its output entirely. Callers pair this with a check that the content and every
   * descendant paint opaquely wherever they paint.
   */
  virtual bool isHiddenByOpaqueInput() const {
    return false;
  }

  /**
   * Draws this layer style onto the canvas using the provided input data.
   * @param canvas The canvas to draw the layer style on.
   * @param input The input data for this layer style.
   * @param alpha The alpha transparency value used for drawing the layer style.
   */
  void draw(Canvas* canvas, const LayerStyleInput& input, float alpha) {
    onDraw(canvas, input, alpha, _blendMode);
  }

 protected:
  /**
   * Invalidates cached rendering of this style on its owning layers and schedules a redraw.
   */
  void invalidateStyle();

  /**
   * Returns resolution-insensitive background bounds that may be represented by downsampling.
   * The non-virtual filterBackground() unions this with filterBackgroundSharp(), so implementers
   * do not need to compute the total. Only include outsets where the visual result remains
   * correct after the shared background surface is downsampled (e.g. blur radius).
   * @param srcRect The scaled bounds of the background content.
   * @param contentScale The scale factor of the background bounds relative to its original size.
   * @return The soft background bounds. The default implementation returns srcRect without
   * expansion.
   */
  virtual Rect filterBackgroundSoft(const Rect& srcRect, float contentScale);

  /**
   * Returns background bounds that require full-resolution sampling.
   * The non-virtual filterBackground() unions this with filterBackgroundSoft(), so implementers
   * do not need to compute the total. Include outsets that must be sampled at full resolution
   * (e.g. refraction displacement).
   * @param srcRect The scaled bounds of the background content.
   * @param contentScale The scale factor of the background bounds relative to its original size.
   * @return The sharp background bounds. The default implementation returns srcRect without
   * expansion.
   */
  virtual Rect filterBackgroundSharp(const Rect& srcRect, float contentScale);

  virtual void onDraw(Canvas* canvas, const LayerStyleInput& input, float alpha,
                      BlendMode blendMode) = 0;

 private:
  BlendMode _blendMode = BlendMode::SrcOver;
  bool _excludeChildEffects = false;

  friend class Layer;
};
}  // namespace tgfx
