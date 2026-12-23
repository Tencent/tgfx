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

#include "tgfx/layers/vectors/TextPath.h"
#include <vector>
#include "Geometry.h"
#include "VectorContext.h"
#include "geometry_evaluation/TextPathGeometry.h"
#include "tgfx/core/PathMeasure.h"

namespace tgfx {
namespace {

tgfx::evaluation::TextPathMatrix ToTextPathMatrix(const Matrix& matrix) {
  tgfx::evaluation::TextPathMatrix result = {};
  result.scaleX = matrix.getScaleX();
  result.skewX = matrix.getSkewX();
  result.translateX = matrix.getTranslateX();
  result.skewY = matrix.getSkewY();
  result.scaleY = matrix.getScaleY();
  result.translateY = matrix.getTranslateY();
  return result;
}

Matrix ToMatrix(const tgfx::evaluation::TextPathMatrix& matrix) {
  return Matrix::MakeAll(matrix.scaleX, matrix.skewX, matrix.translateX, matrix.skewY,
                         matrix.scaleY, matrix.translateY);
}

bool SamplePosTan(void* context, float distance, tgfx::evaluation::TextPathPoint* position,
                  tgfx::evaluation::TextPathPoint* tangent) {
  auto* pathMeasure = static_cast<PathMeasure*>(context);
  Point pos = {};
  Point tan = {};
  if (!pathMeasure->getPosTan(distance, &pos, &tan)) {
    return false;
  }
  position->x = pos.x;
  position->y = pos.y;
  tangent->x = tan.x;
  tangent->y = tan.y;
  return true;
}

}  // namespace

std::shared_ptr<TextPath> TextPath::Make() {
  return std::shared_ptr<TextPath>(new TextPath());
}

void TextPath::setPath(Path value) {
  if (_path == value) {
    return;
  }
  _path = std::move(value);
  invalidateContent();
}

void TextPath::setBaselineOrigin(Point value) {
  if (_baselineOrigin == value) {
    return;
  }
  _baselineOrigin = value;
  invalidateContent();
}

void TextPath::setFirstMargin(float value) {
  if (_firstMargin == value) {
    return;
  }
  _firstMargin = value;
  invalidateContent();
}

void TextPath::setLastMargin(float value) {
  if (_lastMargin == value) {
    return;
  }
  _lastMargin = value;
  invalidateContent();
}

void TextPath::setPerpendicular(bool value) {
  if (_perpendicular == value) {
    return;
  }
  _perpendicular = value;
  invalidateContent();
}

void TextPath::setReversed(bool value) {
  if (_reversed == value) {
    return;
  }
  _reversed = value;
  invalidateContent();
}

void TextPath::setBaselineAngle(float value) {
  if (_baselineAngle == value) {
    return;
  }
  _baselineAngle = value;
  invalidateContent();
}

void TextPath::setForceAlignment(bool value) {
  if (_forceAlignment == value) {
    return;
  }
  _forceAlignment = value;
  invalidateContent();
}

void TextPath::apply(VectorContext* context) {
  if (_path.isEmpty()) {
    return;
  }
  auto pathMeasure = PathMeasure::MakeFrom(_path);
  if (pathMeasure == nullptr) {
    return;
  }
  auto pathLength = pathMeasure->getLength();
  if (pathLength <= 0.0f) {
    return;
  }
  auto glyphGeometries = context->getGlyphGeometries();
  if (glyphGeometries.empty()) {
    return;
  }

  tgfx::evaluation::TextPathOptions options = {};
  options.baselineOrigin = {_baselineOrigin.x, _baselineOrigin.y};
  options.baselineAngle = _baselineAngle;
  options.firstMargin = _firstMargin;
  options.lastMargin = _lastMargin;
  options.perpendicular = _perpendicular;
  options.reversed = _reversed;
  options.forceAlignment = _forceAlignment;

  std::vector<tgfx::evaluation::TextPathGlyph> inputs = {};
  std::vector<Glyph*> glyphs = {};
  for (auto* geometry : glyphGeometries) {
    if (geometry == nullptr || geometry->glyphs.empty()) {
      continue;
    }
    Matrix invertedMatrix = Matrix::I();
    // Singular parents keep the existing identity inverse fallback.
    geometry->matrix.invert(&invertedMatrix);
    const auto parentMatrix = ToTextPathMatrix(geometry->matrix);
    const auto inverseParentMatrix = ToTextPathMatrix(invertedMatrix);
    for (auto& glyph : geometry->glyphs) {
      tgfx::evaluation::TextPathGlyph input = {};
      input.matrix = ToTextPathMatrix(glyph.matrix);
      input.parentMatrix = parentMatrix;
      input.inverseParentMatrix = inverseParentMatrix;
      input.anchor = {glyph.anchor.x, glyph.anchor.y};
      if (_forceAlignment) {
        input.advance = glyph.font.getAdvance(glyph.glyphID);
      }
      inputs.push_back(input);
      glyphs.push_back(&glyph);
    }
  }
  if (inputs.empty()) {
    return;
  }

  tgfx::evaluation::TextPathMeasure measure = {};
  measure.length = pathLength;
  measure.closed = pathMeasure->isClosed();
  measure.context = pathMeasure.get();
  measure.getPosTan = &SamplePosTan;

  std::vector<tgfx::evaluation::TextPathMatrix> outputs = {};
  if (!tgfx::evaluation::EvaluateTextPath(measure, options, inputs, &outputs) ||
      outputs.size() != glyphs.size()) {
    return;
  }
  for (size_t i = 0; i < glyphs.size(); i++) {
    glyphs[i]->matrix = ToMatrix(outputs[i]);
  }
}

}  // namespace tgfx
