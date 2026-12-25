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

#include <vector>
#include "Geometry.h"
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/PathEffect.h"
#include "tgfx/core/PathTypes.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/layers/LayerPaint.h"
#include "tgfx/layers/StrokeAlign.h"
#include "tgfx/layers/vectors/ColorSource.h"

namespace tgfx {

class LayerRecorder;
class VectorContext;

/**
 * Describes the fill/stroke style of a drawing operation.
 */
struct PainterStyle {
  /**
   * Whether the geometry is filled or stroked.
   */
  PaintStyle style = PaintStyle::Fill;
  /**
   * The width of the stroke. Only meaningful when style is Stroke.
   */
  float strokeWidth = 0.0f;
  /**
   * The alignment of the stroke relative to the shape boundary.
   */
  StrokeAlign strokeAlign = StrokeAlign::Center;
};

/**
 * Painter is the base class for objects that perform draw operations on a list of Geometries.
 * It owns the shared traversal flow: walking each captured geometry, splitting the matrix into the
 * inner part (the transform from the shape's defining space into the painter's enclosing group
 * space, captured at apply() time) and the outer part (any further transforms accumulated from
 * outer groups during merging). The outer part is forwarded to the recorder as a CTM so it
 * uniformly affects both the shape and the shader. Subclasses customize how each Geometry is
 * turned into final shapes/text blobs by overriding the prepare hooks.
 */
class Painter {
 public:
  virtual ~Painter() = default;

  /**
   * Applies an alpha multiplier to this painter.
   */
  void applyAlpha(float groupAlpha) {
    alpha *= groupAlpha;
  }

  /**
   * Captures geometry pointers and snapshots their current matrices as the inner-space transforms.
   * Later group-exit or copy transforms update the live geometry matrix only; these snapshots stay
   * unchanged so the outer matrix carries the new transform.
   */
  void captureGeometries(VectorContext* context);

  /**
   * Binds one geometry slot together with the matrix captured for this painter. Later updates to
   * the geometry's matrix stay in the outer transform, while geometry content changes remain
   * visible through the bound slot.
   */
  void bindGeometry(Geometry* geometry, const Matrix& innerMatrix);

  /**
   * Performs the shared traversal: for each captured Geometry, walk shape and glyph runs and emit
   * them through the recorder under the proper CTM.
   */
  void draw(LayerRecorder* recorder);

  /**
   * Creates a copy of this painter.
   */
  virtual std::unique_ptr<Painter> clone() const = 0;

  /**
   * Returns the fill/stroke style of this painter.
   */
  PainterStyle getStyle() const;

  std::shared_ptr<Shader> shader = nullptr;
  std::shared_ptr<ColorSource> colorSource = nullptr;
  BlendMode blendMode = BlendMode::SrcOver;
  float alpha = 1.0f;
  LayerPlacement placement = LayerPlacement::Background;
  std::vector<Geometry*> geometries = {};
  std::vector<Matrix> innerMatrices = {};

 protected:
  /**
   * Subclass hook for shape geometries. The supplied innerShape has already been mapped into the
   * enclosing group space (i.e. Shape::ApplyMatrix(originalShape, innerMatrices[index])), so any
   * bounds read from it are in that space. innerShape is guaranteed non-null; the base `draw`
   * skips geometries whose ApplyMatrix result is null (degenerate innerMatrix). outerMatrix is
   * applied as CTM around the emit, and the shader wrapped via wrapShaderWithFit lives in the
   * same inner-group space as the bounds. Subclasses may further modify the shape and must
   * populate paint.shader; style, stroke, strokeAlign and pathEffect may be set when applicable.
   * Return nullptr to skip emission.
   */
  virtual std::shared_ptr<Shape> prepareShape(std::shared_ptr<Shape> innerShape, size_t index,
                                              LayerPaint* paint) = 0;

  /**
   * Subclass hook for glyph runs. Unlike prepareShape, the TextBlob stays in run-local space:
   * run.matrix, innerMatrix, and outerMatrix are all folded into the recorder CTM, so bounds read
   * from run.textBlob (e.g. getTightBounds()) are in run-local space and the shader returned by
   * wrapShaderWithFit must use the same space. A run emits at most one drawable kind — when
   * neither `textBlob` nor `shape` is set, populated paints are skipped; otherwise either the
   * TextBlob or the Shape is emitted, possibly with multiple paints (e.g. a base paint plus a
   * fill-color overlay). Stroke alignment and path effects are carried on each paint and applied
   * by ShapeContent at draw time. Return with empty paints to skip emission explicitly.
   */
  struct GlyphRunEmit {
    std::shared_ptr<TextBlob> textBlob = nullptr;
    std::shared_ptr<Shape> shape = nullptr;
    std::vector<LayerPaint> paints = {};
  };
  virtual GlyphRunEmit prepareGlyphRun(const StyledGlyphRun& run, size_t index) = 0;

  /**
   * Wraps the painter's shader with a fit matrix derived from the supplied inner-space bounds.
   * Returns the original shader unchanged when the color source does not opt into per-geometry
   * fit. Callers must ensure `shader` is non-null whenever `colorSource->fitsToGeometry()` is
   * true; the fit branch dereferences the shader pointer.
   */
  std::shared_ptr<Shader> wrapShaderWithFit(const Rect& innerBounds) const;

  /**
   * Builds a base LayerPaint pre-populated with the painter's blendMode/alpha/placement.
   */
  LayerPaint makeBasePaint() const;

  /**
   * Returns the fill/stroke style of this painter.
   */
  virtual PainterStyle onGetStyle() const = 0;

 private:
  /**
   * Computes outerMatrix = inv(innerMatrix) * geometry->matrix for the geometry at the given
   * index. Returns the identity matrix when the inner matrix is not invertible.
   */
  Matrix computeOuterMatrix(size_t index) const;
};

/**
 * Creates a fill painter from resolved fill parameters without capturing geometries. The caller
 * binds the finalized geometry slots through Painter::bindGeometry(), which lets shared vector
 * evaluation reuse the fill interpretation without re-capturing or re-binding slots.
 */
std::unique_ptr<Painter> MakeFillPainter(std::shared_ptr<Shader> shader,
                                         std::shared_ptr<ColorSource> colorSource,
                                         PathFillType fillRule, BlendMode blendMode, float alpha,
                                         LayerPlacement placement);

/**
 * Creates a stroke painter from resolved stroke parameters without capturing geometries. The
 * caller binds the finalized geometry slots through Painter::bindGeometry(); dash patterns arrive
 * as a prepared PathEffect so StrokeStyle can reuse its cached effect.
 */
std::unique_ptr<Painter> MakeStrokePainter(std::shared_ptr<Shader> shader,
                                           std::shared_ptr<ColorSource> colorSource,
                                           const Stroke& stroke, StrokeAlign strokeAlign,
                                           std::shared_ptr<PathEffect> pathEffect,
                                           BlendMode blendMode, float alpha,
                                           LayerPlacement placement);

}  // namespace tgfx
