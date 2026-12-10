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

#include "tgfx/layers/ShapeLayer.h"
#include "core/utils/MathExtra.h"
#include "layers/DashEffect.h"
#include "layers/TilePerformanceLog.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Paint.h"
#include "tgfx/layers/LayerPaint.h"
#include "tgfx/layers/LayerRecorder.h"
#include "tgfx/layers/layerstyles/StyledShape.h"

namespace tgfx {
static size_t CountVisibleShapeStyles(const std::vector<std::shared_ptr<ShapeStyle>>& styles) {
  size_t count = 0;
  for (const auto& style : styles) {
    if (style && !FloatNearlyZero(style->color().alpha)) {
      ++count;
    }
  }
  return count;
}

std::shared_ptr<ShapeLayer> ShapeLayer::Make() {
  return std::shared_ptr<ShapeLayer>(new ShapeLayer());
}

Path ShapeLayer::path() const {
  if (_shape == nullptr) {
    return {};
  }
  return _shape->isSimplePath() ? _shape->getPath() : Path();
}

void ShapeLayer::setPath(Path path) {
  if (_shape && _shape->isSimplePath() && _shape->getPath() == path) {
    return;
  }
  auto bounds = path.getBounds();
  TilePerformanceLog::LogShapePath(name().c_str(), static_cast<int>(type()), path.countVerbs(),
                                   path.countPoints(), bounds.width(), bounds.height());
  _shape = Shape::MakeFrom(std::move(path));
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "path");
  invalidateContent();
}

void ShapeLayer::setShape(std::shared_ptr<Shape> value) {
  if (_shape == value) {
    return;
  }
  if (value != nullptr && value->isSimplePath()) {
    auto shapePath = value->getPath();
    auto bounds = shapePath.getBounds();
    TilePerformanceLog::LogShapePath(name().c_str(), static_cast<int>(type()),
                                     shapePath.countVerbs(), shapePath.countPoints(),
                                     bounds.width(), bounds.height());
  } else {
    TilePerformanceLog::LogShapePath(name().c_str(), static_cast<int>(type()), -1, -1, 0.0f, 0.0f);
  }
  _shape = std::move(value);
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "shape");
  invalidateContent();
}

void ShapeLayer::setFillStyles(std::vector<std::shared_ptr<ShapeStyle>> fills) {
  if (_fillStyles.size() == fills.size() &&
      std::equal(_fillStyles.begin(), _fillStyles.end(), fills.begin())) {
    return;
  }
  _fillStyles = std::move(fills);
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "fills");
  invalidateContent();
}

void ShapeLayer::removeFillStyles() {
  if (_fillStyles.empty()) {
    return;
  }
  _fillStyles = {};
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "fillStyles");
  invalidateContent();
}

void ShapeLayer::setFillStyle(std::shared_ptr<ShapeStyle> fillStyle) {
  if (fillStyle == nullptr) {
    removeFillStyles();
  } else {
    setFillStyles({std::move(fillStyle)});
  }
}

void ShapeLayer::addFillStyle(std::shared_ptr<ShapeStyle> fillStyle) {
  if (fillStyle == nullptr) {
    return;
  }
  _fillStyles.push_back(std::move(fillStyle));
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "fillStyle");
  invalidateContent();
}

void ShapeLayer::setStrokeStyles(std::vector<std::shared_ptr<ShapeStyle>> strokes) {
  if (_strokeStyles.size() == strokes.size() &&
      std::equal(_strokeStyles.begin(), _strokeStyles.end(), strokes.begin())) {
    return;
  }
  _strokeStyles = std::move(strokes);
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "strokeStyles");
  invalidateContent();
}

void ShapeLayer::removeStrokeStyles() {
  if (_strokeStyles.empty()) {
    return;
  }
  _strokeStyles = {};
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "strokeStyles");
  invalidateContent();
}

void ShapeLayer::setStrokeStyle(std::shared_ptr<ShapeStyle> stroke) {
  if (stroke == nullptr) {
    removeStrokeStyles();
  } else {
    setStrokeStyles({std::move(stroke)});
  }
}

void ShapeLayer::addStrokeStyle(std::shared_ptr<ShapeStyle> strokeStyle) {
  if (strokeStyle == nullptr) {
    return;
  }
  _strokeStyles.push_back(std::move(strokeStyle));
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "strokeStyle");
  invalidateContent();
}

void ShapeLayer::setLineCap(LineCap cap) {
  if (stroke.cap == cap) {
    return;
  }
  stroke.cap = cap;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "lineCap");
  invalidateContent();
}

void ShapeLayer::setLineJoin(LineJoin join) {
  if (stroke.join == join) {
    return;
  }
  stroke.join = join;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "lineJoin");
  invalidateContent();
}

void ShapeLayer::setMiterLimit(float limit) {
  if (stroke.miterLimit == limit) {
    return;
  }
  stroke.miterLimit = limit;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "miterLimit");
  invalidateContent();
}

void ShapeLayer::setLineWidth(float width) {
  if (stroke.width == width) {
    return;
  }
  stroke.width = width;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "lineWidth");
  invalidateContent();
}

void ShapeLayer::setLineDashPattern(const std::vector<float>& pattern) {
  if (_lineDashPattern.size() == pattern.size() &&
      std::equal(_lineDashPattern.begin(), _lineDashPattern.end(), pattern.begin())) {
    return;
  }
  _lineDashPattern = pattern;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "lineDashPattern");
  invalidateContent();
}

void ShapeLayer::setLineDashPhase(float phase) {
  if (_lineDashPhase == phase) {
    return;
  }
  _lineDashPhase = phase;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "lineDashPhase");
  invalidateContent();
}

void ShapeLayer::setLineDashAdaptive(bool adaptive) {
  if (shapeBitFields.lineDashAdaptive == adaptive) {
    return;
  }
  shapeBitFields.lineDashAdaptive = adaptive;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "lineDashAdaptive");
  invalidateContent();
}

void ShapeLayer::setStrokeAlign(StrokeAlign align) {
  auto alignment = static_cast<uint8_t>(align);
  if (shapeBitFields.strokeAlign == alignment) {
    return;
  }
  shapeBitFields.strokeAlign = alignment;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "strokeAlign");
  invalidateContent();
}

void ShapeLayer::setStrokeOnTop(bool value) {
  if (shapeBitFields.strokeOnTop == value) {
    return;
  }
  shapeBitFields.strokeOnTop = value;
  TilePerformanceLog::LogDirtyCause(name().c_str(), static_cast<int>(type()), "strokeOnTop");
  invalidateContent();
}

ShapeLayer::ShapeLayer() {
  memset(&shapeBitFields, 0, sizeof(shapeBitFields));
}

void ShapeLayer::onUpdateContent(LayerRecorder* recorder) {
  if (_shape == nullptr) {
    return;
  }

  if (_fillStyles.empty() && _strokeStyles.empty()) {
    return;
  }

  if (!_fillStyles.empty()) {
    for (const auto& style : _fillStyles) {
      LayerPaint paint(style->color(), style->blendMode());
      paint.shader = style->shader();
      recorder->addShape(_shape, &paint);
    }
  } else {
    // Create a contour-only content for the shape (transparent color, no shader)
    LayerPaint paint = LayerPaint(Color::Transparent());
    recorder->addShape(_shape, &paint);
  }

  if (!_strokeStyles.empty()) {
    auto strokeAlign = static_cast<StrokeAlign>(shapeBitFields.strokeAlign);
    std::shared_ptr<PathEffect> dashEffect = nullptr;
    if (!_lineDashPattern.empty()) {
      dashEffect = CreateDashPathEffect(_lineDashPattern, _lineDashPhase,
                                        shapeBitFields.lineDashAdaptive, stroke);
    }
    for (const auto& style : _strokeStyles) {
      LayerPaint paint(style->color(), style->blendMode());
      paint.shader = style->shader();
      if (shapeBitFields.strokeOnTop) {
        paint.placement = LayerPlacement::Foreground;
      }
      paint.style = PaintStyle::Stroke;
      paint.stroke = stroke;
      paint.strokeAlign = strokeAlign;
      paint.pathEffect = dashEffect;
      recorder->addShape(_shape, &paint);
    }
  }
}

std::optional<StyledShape> ShapeLayer::onGetContentShape() {
  if (_shape == nullptr) {
    return std::nullopt;
  }
  auto fillCount = CountVisibleShapeStyles(_fillStyles);
  auto strokeCount = CountVisibleShapeStyles(_strokeStyles);
  if (strokeCount == 0 && fillCount == 0) {
    return std::nullopt;
  }

  auto type = StyledShapeType::FillStroke;
  if (strokeCount == 0) {
    type = StyledShapeType::Fill;
  } else if (fillCount == 0) {
    type = StyledShapeType::Stroke;
  }
  // The dash pattern is intentionally ignored here: spread expands the stroke outline, and a dash
  // only changes how that outline is displayed, not its geometry, so it is treated as a solid
  // stroke. Stacked stroke styles share the layer's single line width and alignment (they only
  // differ in color), so the contour stays exact no matter how many are stacked.
  return StyledShape::Make(Shape::MakeFrom(_shape->getPath()), type, stroke.width,
                           static_cast<StrokeAlign>(shapeBitFields.strokeAlign));
}
}  // namespace tgfx
