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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cmath>
#include <optional>
#include "core/DrawContext.h"
#include "core/utils/MathExtra.h"
#include "tgfx/core/Brush.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/Picture.h"
#include "tgfx/core/Shape.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/core/TextBlob.h"
#include "tgfx/layers/layerstyles/StyledShape.h"

namespace tgfx {

/**
 * Reads back the shape a layer's geometry recording covers by playing its picture back, instead of
 * re-deriving it from the elements behind it. Any draw that is not the same outline rejects the
 * extraction, so callers fall back to a non-vector path rather than covering part of the layer.
 * Consecutive text runs may append their glyph contours into one text outline only when their
 * bounds do not overlap; overlapping runs reject because fill rules could cancel into holes.
 */
class GeometryShapeContext : public DrawContext, public Picture::AbortCallback {
 public:
  /**
   * Returns the single shape the picture covers, already in layer coordinates, or nullopt when the
   * picture paints anything beyond that one outline. contentScale is the scale the recording canvas
   * was scaled by.
   */
  static std::optional<StyledShape> Extract(const std::shared_ptr<Picture>& picture,
                                            float contentScale) {
    if (picture == nullptr || FloatNearlyZero(contentScale)) {
      return std::nullopt;
    }
    GeometryShapeContext context = {};
    context.scale = contentScale;
    // The same object aborts the playback: once a draw rejects the extraction no later record can
    // add a shape back, so the rest of the picture does not have to be read.
    picture->playback(&context, Matrix::I(), ClipStack(), &context);
    return context.finish();
  }

  bool abort() override {
    return state == State::Rejected;
  }

  void drawFill(const Brush&) override {
    reject();
  }

  void drawRect(const Rect& rect, const Matrix& matrix, const ClipStack& clip, const Brush& brush,
                const Stroke* stroke) override {
    if (!accept(brush, clip, stroke)) {
      return;
    }
    Path path = {};
    if (TryMakeLayerRRect(RRect::MakeRect(rect), matrix, &path)) {
      addPath(std::move(path), matrix, nullptr, false, true);
      return;
    }
    path.addRect(rect);
    addPath(std::move(path), matrix, nullptr);
  }

  void drawRRect(const RRect& rRect, const Matrix& matrix, const ClipStack& clip,
                 const Brush& brush, const Stroke* stroke) override {
    if (!accept(brush, clip, stroke)) {
      return;
    }
    Path path = {};
    if (TryMakeLayerRRect(rRect, matrix, &path)) {
      addPath(std::move(path), matrix, nullptr, false, true);
      return;
    }
    path.addRRect(rRect);
    addPath(std::move(path), matrix, nullptr);
  }

  void drawPath(const Path& path, const Matrix& matrix, const ClipStack& clip,
                const Brush& brush) override {
    if (!accept(brush, clip, nullptr)) {
      return;
    }
    if (!path.isInverseFillType()) {
      RRect rRect = {};
      Path layerPath = {};
      if (path.isRRect(&rRect) && TryMakeLayerRRect(rRect, matrix, &layerPath)) {
        addPath(std::move(layerPath), matrix, nullptr, false, true);
        return;
      }
    }
    addPath(path, matrix, nullptr);
  }

  void drawShape(std::shared_ptr<Shape> shape, const Matrix& matrix, const ClipStack& clip,
                 const Brush& brush, const Stroke* stroke) override {
    if (!accept(brush, clip, stroke)) {
      return;
    }
    // The same shape instance under the same matrix repeats the outline we already hold, so the
    // path never has to be built again for the painters sharing one geometry.
    if (shape != nullptr && candidate.source == shape && candidate.matrix == matrix) {
      return;
    }
    if (shape == nullptr) {
      reject();
      return;
    }
    // Read the path before the move: argument evaluation order is unspecified, and moving the shape
    // first would leave the path being read from an empty pointer.
    auto path = shape->getPath();
    if (path.isInverseFillType()) {
      reject();
      return;
    }
    RRect rRect = {};
    Path layerPath = {};
    if (path.isRRect(&rRect) && TryMakeLayerRRect(rRect, matrix, &layerPath)) {
      addPath(std::move(layerPath), matrix, std::move(shape), false, true);
      return;
    }
    addPath(std::move(path), matrix, std::move(shape));
  }

  void drawMesh(std::shared_ptr<Mesh>, const Matrix&, const ClipStack&, const Brush&) override {
    // Mesh coverage comes from its vertices, and a mesh cannot be sampled as one outline.
    reject();
  }

  void drawImage(std::shared_ptr<Image>, const SamplingOptions&, const Matrix&, const ClipStack&,
                 const Brush&) override {
    reject();
  }

  void drawImageRect(std::shared_ptr<Image>, const Rect&, const Rect&, const SamplingOptions&,
                     const Matrix&, const ClipStack&, const Brush&, SrcRectConstraint,
                     const Rect*) override {
    reject();
  }

  void drawTextBlob(std::shared_ptr<TextBlob> textBlob, const Matrix& matrix, const ClipStack& clip,
                    const Brush& brush, const Stroke* stroke) override {
    if (!accept(brush, clip, stroke)) {
      return;
    }
    if (textBlob == nullptr) {
      reject();
      return;
    }
    // Color glyphs paint without outline coverage, so a path built from the rest would cover less
    // than the recording paints.
    for (auto run : *textBlob) {
      if (!(run.font.hasOutlines() && !run.font.hasColor())) {
        reject();
        return;
      }
    }
    auto shape = Shape::MakeFrom(textBlob);
    if (shape == nullptr) {
      reject();
      return;
    }
    // Read the path before the move, for the same reason as drawShape().
    auto path = shape->getPath();
    addPath(std::move(path), matrix, std::move(shape), true);
  }

  void drawPicture(std::shared_ptr<Picture> picture, const Matrix& matrix,
                   const ClipStack& clip) override {
    if (state == State::Rejected || picture == nullptr) {
      return;
    }
    // A nested picture only adds draw records to the same recording, so playback continues in this
    // context with the state it was drawn under.
    picture->playback(this, matrix, clip, this);
  }

  void drawLayer(std::shared_ptr<Picture>, std::shared_ptr<ImageFilter>, const Matrix&,
                 const ClipStack&, const Brush&) override {
    // The nested picture goes through an offscreen layer, so its pixels are not this geometry.
    reject();
  }

 private:
  // NoCandidate: nothing has been seen yet. Candidate: one outline is held and every draw so far
  // has confirmed it. Rejected: a draw could not be expressed as that one outline, and a rejection
  // is final -- no later draw can turn the picture back into a single shape.
  enum class State { NoCandidate, Candidate, Rejected };

  struct Candidate {
    Path path = {};
    Matrix matrix = Matrix::I();
    std::shared_ptr<Shape> source = nullptr;
    bool isText = false;
  };

  void reject() {
    state = State::Rejected;
  }

  /**
   * Returns false when this draw cannot contribute to a single shape: a stroke, a clip, an image
   * shader or a mask filter all make the pixels differ from the fill path.
   */
  bool accept(const Brush& brush, const ClipStack& clip, const Stroke* stroke) {
    if (state == State::Rejected) {
      return false;
    }
    if (stroke != nullptr) {
      reject();
      return false;
    }
    if (clip.state() != ClipState::WideOpen) {
      reject();
      return false;
    }
    if (brush.shader != nullptr || brush.maskFilter != nullptr) {
      reject();
      return false;
    }
    return true;
  }

  void addPath(Path path, const Matrix& matrix, std::shared_ptr<Shape> source, bool isText = false,
               bool inLayerSpace = false) {
    if (state == State::Rejected) {
      return;
    }
    if (path.isEmpty()) {
      reject();
      return;
    }
    // Inverse coverage is the complement of the outline, so it is not the area the layer covers.
    if (path.isInverseFillType()) {
      reject();
      return;
    }
    if (!inLayerSpace) {
      path.transform(toLayerMatrix(matrix));
    }
    if (state == State::NoCandidate) {
      candidate.path = std::move(path);
      candidate.matrix = matrix;
      candidate.source = std::move(source);
      candidate.isText = isText;
      state = State::Candidate;
      return;
    }
    if (path == candidate.path) {
      return;
    }
    // Consecutive text runs may append their contours into one text outline only when their
    // bounds do not overlap. Overlapping runs can interact through fill-rule winding (a glyph hole
    // cancelling another glyph's fill), so appending them would not describe the painted union;
    // reject those and other multiple-shape recordings to the conservative AlphaMask path.
    if (isText && candidate.isText) {
      auto overlap = candidate.path.getBounds();
      if (!overlap.intersect(path.getBounds()) && candidate.path.addPath(path)) {
        return;
      }
    }
    reject();
  }

  // Rebuilds a rectangle or rounded rectangle in layer space from its primitive when the layer
  // matrix only scales and translates it. Transforming the path itself pushes the corner conics
  // through float math, so the four radii stop being bit-identical at some content scales; a
  // shape consumer can then flip the layer between its analytical and height-field paths.
  bool TryMakeLayerRRect(const RRect& rRect, const Matrix& matrix, Path* path) const {
    auto layerMatrix = toLayerMatrix(matrix);
    if (layerMatrix.hasPerspective() || layerMatrix.getSkewX() != 0.0f ||
        layerMatrix.getSkewY() != 0.0f || !(layerMatrix.getScaleX() > 0.0f) ||
        !(layerMatrix.getScaleY() > 0.0f) || !std::isfinite(layerMatrix.getScaleX()) ||
        !std::isfinite(layerMatrix.getScaleY()) || !std::isfinite(layerMatrix.getTranslateX()) ||
        !std::isfinite(layerMatrix.getTranslateY())) {
      return false;
    }
    auto rect = layerMatrix.mapRect(rRect.rect());
    if (rRect.isOval()) {
      path->addRRect(RRect::MakeOval(rect));
      return true;
    }
    auto scaleX = layerMatrix.getScaleX();
    auto scaleY = layerMatrix.getScaleY();
    auto radii = rRect.radii();
    std::array<Point, 4> scaledRadii = {};
    for (size_t index = 0; index < scaledRadii.size(); index++) {
      scaledRadii[index] = Point::Make(radii[index].x * scaleX, radii[index].y * scaleY);
    }
    path->addRRect(RRect::MakeRectRadii(rect, scaledRadii, rRect.smoothness()));
    return true;
  }

  // The recording canvas is scaled by contentScale, so undo it to land in layer coordinates. The
  // image offset keeps the scaled coordinates; mixing the two would move the shape off the pixels.
  Matrix toLayerMatrix(const Matrix& matrix) const {
    if (!matrix.hasPerspective() && matrix.getSkewX() == 0.0f && matrix.getSkewY() == 0.0f) {
      // Dividing the scale components directly recovers the exact identity for a pure content
      // scale; multiplying by the reciprocal leaves a one-ulp round trip that changes extracted
      // shape bounds across zoom and defeats zoom-independent source cache keys.
      return Matrix::MakeAll(matrix.getScaleX() / scale, 0.0f, matrix.getTranslateX() / scale, 0.0f,
                             matrix.getScaleY() / scale, matrix.getTranslateY() / scale);
    }
    Matrix result = Matrix::MakeScale(1.0f / scale);
    result.preConcat(matrix);
    return result;
  }

  std::optional<StyledShape> finish() {
    if (state != State::Candidate) {
      return std::nullopt;
    }
    auto shape = Shape::MakeFrom(std::move(candidate.path));
    if (shape == nullptr) {
      return std::nullopt;
    }
    return StyledShape::Make(std::move(shape), StyledShapeType::Fill, 0.0f, StrokeAlign::Center);
  }

  State state = State::NoCandidate;
  Candidate candidate = {};
  float scale = 1.0f;
};

}  // namespace tgfx
