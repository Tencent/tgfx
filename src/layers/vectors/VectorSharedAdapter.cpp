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

#include "VectorSharedAdapter.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>
#include "Painter.h"
#include "VectorContext.h"
#include "VectorGeometryUtils.h"
#include "core/PathKitBridge.h"
#include "core/PathRef.h"
#include "core/PolystarGeometry.h"
#include "core/VectorPathTrim.h"
#include "core/shapes/ProviderShape.h"
#include "layers/DashEffect.h"
#include "tgfx/core/PathProvider.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/layers/vectors/Ellipse.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/Polystar.h"
#include "tgfx/layers/vectors/Rectangle.h"
#include "tgfx/layers/vectors/Repeater.h"
#include "tgfx/layers/vectors/ShapePath.h"
#include "tgfx/layers/vectors/StrokeStyle.h"
#include "tgfx/layers/vectors/TrimPath.h"
#include "tgfx/layers/vectors/VectorGroup.h"
#include "vector/RepeaterGeometry.h"
#include "vector/VectorScope.h"

namespace tgfx {

struct HostSource final {
  enum class Kind : uint8_t { Path, Polystar };

  Kind kind = Kind::Path;
  Path sourcePath = {};
  bool hasSourcePath = false;
  evaluation::PolystarGeometry polystar = {};
  Rect bounds = Rect::MakeEmpty();
  PathFillType fillType = PathFillType::Winding;
  bool simplePath = false;
  bool parameterFailed = false;
  size_t pointCount = 0;
};

namespace {

// The cache key records local geometry, modifiers and group boundaries only. Paint values,
// group/copy transforms and group/copy alpha stay out so paint-only and pose-only changes keep
// reusing the cached slot Shape and recipe instances.
static constexpr uint64_t KEY_MARKER_POLYSTAR = 1;
static constexpr uint64_t KEY_MARKER_TRIM = 2;
static constexpr uint64_t KEY_MARKER_REPEATER = 3;
static constexpr uint64_t KEY_MARKER_GROUP = 4;
static constexpr uint64_t KEY_MARKER_GROUP_END = 5;
static constexpr uint64_t KEY_MARKER_RECTANGLE = 6;
static constexpr uint64_t KEY_MARKER_ELLIPSE = 7;
static constexpr uint64_t KEY_MARKER_SHAPEPATH = 8;

bool IsFiniteMatrix(const vector::Matrix& matrix) {
  return std::isfinite(matrix.scaleX) && std::isfinite(matrix.skewX) &&
         std::isfinite(matrix.translateX) && std::isfinite(matrix.skewY) &&
         std::isfinite(matrix.scaleY) && std::isfinite(matrix.translateY);
}

vector::Matrix ToVectorMatrix(const Matrix& matrix) {
  vector::Matrix result = {};
  result.scaleX = matrix.getScaleX();
  result.skewX = matrix.getSkewX();
  result.translateX = matrix.getTranslateX();
  result.skewY = matrix.getSkewY();
  result.scaleY = matrix.getScaleY();
  result.translateY = matrix.getTranslateY();
  return result;
}

Matrix ToTGFXMatrix(const vector::Matrix& matrix) {
  return Matrix::MakeAll(matrix.scaleX, matrix.skewX, matrix.translateX, matrix.skewY,
                         matrix.scaleY, matrix.translateY);
}

PathFillType ToPathFillType(FillRule fillRule) {
  switch (fillRule) {
    case FillRule::Winding:
      return PathFillType::Winding;
    case FillRule::EvenOdd:
      return PathFillType::EvenOdd;
  }
  return PathFillType::Winding;
}

void AppendWord(std::vector<uint64_t>* key, uint64_t value) {
  key->push_back(value);
}

void AppendFloat(std::vector<uint64_t>* key, float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  key->push_back(static_cast<uint64_t>(bits));
}

void AppendBool(std::vector<uint64_t>* key, bool value) {
  key->push_back(value ? 1 : 0);
}

void AppendRectangleKey(const Rectangle* rectangle, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_RECTANGLE);
  AppendFloat(key, rectangle->position().x);
  AppendFloat(key, rectangle->position().y);
  AppendFloat(key, rectangle->size().width);
  AppendFloat(key, rectangle->size().height);
  const auto& roundness = rectangle->roundness();
  for (size_t index = 0; index < roundness.size(); ++index) {
    AppendFloat(key, roundness[index]);
  }
  AppendFloat(key, rectangle->smoothness());
  AppendBool(key, rectangle->reversed());
}

void AppendEllipseKey(const Ellipse* ellipse, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_ELLIPSE);
  AppendFloat(key, ellipse->position().x);
  AppendFloat(key, ellipse->position().y);
  AppendFloat(key, ellipse->size().width);
  AppendFloat(key, ellipse->size().height);
  AppendBool(key, ellipse->reversed());
}

void AppendShapePathKey(const ShapePath* shapePath, std::vector<uint64_t>* key,
                        std::vector<Path>* keyPaths) {
  AppendWord(key, KEY_MARKER_SHAPEPATH);
  AppendBool(key, shapePath->reversed());
  keyPaths->push_back(shapePath->path());
}

void AppendPolystarKey(const Polystar* polystar, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_POLYSTAR);
  AppendFloat(key, polystar->position().x);
  AppendFloat(key, polystar->position().y);
  AppendWord(key, static_cast<uint64_t>(polystar->polystarType()));
  AppendFloat(key, polystar->pointCount());
  AppendFloat(key, polystar->rotation());
  AppendFloat(key, polystar->outerRadius());
  AppendFloat(key, polystar->outerRoundness());
  AppendFloat(key, polystar->innerRadius());
  AppendFloat(key, polystar->innerRoundness());
  AppendBool(key, polystar->reversed());
}

void AppendTrimKey(const TrimPath* trimPath, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_TRIM);
  AppendFloat(key, trimPath->start());
  AppendFloat(key, trimPath->end());
  AppendFloat(key, trimPath->offset());
  AppendWord(key, static_cast<uint64_t>(trimPath->trimType()));
}

void AppendRepeaterKey(const Repeater* repeater, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_REPEATER);
  AppendFloat(key, repeater->copies());
  AppendFloat(key, repeater->offset());
  AppendWord(key, static_cast<uint64_t>(repeater->order()));
}

evaluation::RepeaterCopyValues ToRepeaterCopyValues(const Repeater* repeater) {
  evaluation::RepeaterCopyValues values = {};
  values.copies = repeater->copies();
  values.offset = repeater->offset();
  values.anchorX = repeater->anchor().x;
  values.anchorY = repeater->anchor().y;
  values.positionX = repeater->position().x;
  values.positionY = repeater->position().y;
  values.rotation = repeater->rotation();
  values.scaleX = repeater->scale().x;
  values.scaleY = repeater->scale().y;
  values.startAlpha = repeater->startAlpha();
  values.endAlpha = repeater->endAlpha();
  return values;
}

evaluation::PolystarGeometry ToPolystarGeometry(const Polystar* polystar) {
  evaluation::PolystarGeometry geometry = {};
  geometry.polygon = polystar->polystarType() == PolystarType::Polygon;
  geometry.pointCount = polystar->pointCount();
  geometry.rotation = polystar->rotation();
  geometry.outerRadius = evaluation::ResolvePolystarRadius(polystar->outerRadius(), 1.0f);
  geometry.outerRoundness = polystar->outerRoundness();
  geometry.innerRadius = evaluation::ResolvePolystarRadius(polystar->innerRadius(), 1.0f);
  geometry.innerRoundness = polystar->innerRoundness();
  geometry.reversed = polystar->reversed();
  geometry.center = {polystar->position().x, polystar->position().y};
  geometry.scale = 1.0f;
  geometry.forceCurves = false;
  return geometry;
}

bool AllocateId(uint64_t* nextId, uint64_t* outId) {
  if (nextId == nullptr || outId == nullptr || *nextId == std::numeric_limits<uint64_t>::max()) {
    return false;
  }
  *outId = *nextId;
  *nextId += 1;
  return true;
}

bool HasDropStep(const std::vector<vector::TrimStep>& trims) {
  for (const auto& step : trims) {
    if (step.action == evaluation::TrimSlotAction::Drop) {
      return true;
    }
  }
  return false;
}

bool TrimStepsEqual(const vector::TrimStep& left, const vector::TrimStep& right) {
  return left.modifierId == right.modifierId && left.action == right.action &&
         left.reverseInput == right.reverseInput && left.localStart == right.localStart &&
         left.localEnd == right.localEnd;
}

bool TrimStepsEqual(const std::vector<vector::TrimStep>& left,
                    const std::vector<vector::TrimStep>& right) {
  if (left.size() != right.size()) {
    return false;
  }
  for (size_t index = 0; index < left.size(); ++index) {
    if (!TrimStepsEqual(left[index], right[index])) {
      return false;
    }
  }
  return true;
}

bool RepeaterCopyStepsEqual(const std::vector<vector::RepeaterCopyStep>& left,
                            const std::vector<vector::RepeaterCopyStep>& right) {
  if (left.size() != right.size()) {
    return false;
  }
  for (size_t index = 0; index < left.size(); ++index) {
    if (left[index].repeaterId != right[index].repeaterId ||
        left[index].copyIndex != right[index].copyIndex) {
      return false;
    }
  }
  return true;
}

struct StyleSource final {
  const FillStyle* fillStyle = nullptr;
  const StrokeStyle* strokeStyle = nullptr;
};

enum class LayoutOpKind : uint8_t {
  AddGeometry,
  AddStyle,
  Trim,
  Repeat,
  BeginGroup,
  EndGroup,
};

struct LayoutOp final {
  LayoutOpKind kind = LayoutOpKind::AddGeometry;
  vector::GeometryId geometryId = 0;
  vector::StyleId styleId = 0;
  vector::Matrix matrix = {};
  size_t pointCount = 0;
  float alpha = 1.0f;
  float start = 0.0f;
  float end = 0.0f;
  float offset = 0.0f;
  vector::TrimKind trimKind = vector::TrimKind::Separate;
  uint64_t modifierId = 0;
  evaluation::RepeaterCopyValues repeatValues = {};
  evaluation::RepeaterOrder repeatOrder = evaluation::RepeaterOrder::AboveOriginal;
  uint64_t repeaterId = 0;
};

using SharedSourceMap = std::unordered_map<vector::GeometryId, std::shared_ptr<const HostSource>>;
using StyleSourceMap = std::unordered_map<vector::StyleId, StyleSource>;

struct CollectState final {
  std::vector<uint64_t> key = {};
  std::vector<Path> keyPaths = {};
  std::vector<LayoutOp> ops = {};
  SharedSourceMap sources = {};
  StyleSourceMap styleSources = {};
  uint64_t nextGeometryId = 1;
  uint64_t nextStyleId = 1;
  uint64_t nextTrimId = 1;
  uint64_t nextRepeaterId = 1;
};

std::shared_ptr<const HostSource> CreatePathHostSource(const Path& sourcePath, const Rect& bounds,
                                                       PathFillType fillType, bool simplePath,
                                                       size_t pointCount) {
  auto source = std::make_shared<HostSource>();
  source->kind = HostSource::Kind::Path;
  source->sourcePath = sourcePath;
  source->hasSourcePath = true;
  source->bounds = bounds;
  source->fillType = fillType;
  source->simplePath = simplePath;
  source->parameterFailed = false;
  source->pointCount = pointCount;
  return source;
}

void AppendGeometryOp(CollectState* state, vector::GeometryId geometryId,
                      const vector::Matrix& matrix, size_t pointCount) {
  LayoutOp op = {};
  op.kind = LayoutOpKind::AddGeometry;
  op.geometryId = geometryId;
  op.matrix = matrix;
  op.pointCount = pointCount;
  state->ops.push_back(std::move(op));
}

bool CollectRectangle(const Rectangle* rectangle, CollectState* state) {
  if (rectangle == nullptr || state == nullptr) {
    return false;
  }
  Path path = {};
  if (!detail::BuildRectangleGeometryPath(rectangle->position(), rectangle->size(),
                                          rectangle->roundness(), rectangle->smoothness(),
                                          rectangle->reversed(), &path)) {
    return true;
  }
  if (path.isEmpty() && !path.isInverseFillType()) {
    return true;
  }
  if (!IsFiniteVectorPath(path)) {
    return false;
  }
  AppendRectangleKey(rectangle, &state->key);
  uint64_t geometryId = 0;
  if (!AllocateId(&state->nextGeometryId, &geometryId)) {
    return false;
  }
  const size_t pointCount = CountVectorPathPoints(path);
  auto source = CreatePathHostSource(path, path.getBounds(), path.getFillType(), true, pointCount);
  if (!state->sources.emplace(geometryId, std::move(source)).second) {
    return false;
  }
  AppendGeometryOp(state, geometryId, vector::Matrix{}, pointCount);
  return true;
}

bool CollectEllipse(const Ellipse* ellipse, CollectState* state) {
  if (ellipse == nullptr || state == nullptr) {
    return false;
  }
  Path path = {};
  if (!detail::BuildEllipseGeometryPath(ellipse->position(), ellipse->size(), ellipse->reversed(),
                                        &path)) {
    return true;
  }
  if (path.isEmpty() && !path.isInverseFillType()) {
    return true;
  }
  if (!IsFiniteVectorPath(path)) {
    return false;
  }
  AppendEllipseKey(ellipse, &state->key);
  uint64_t geometryId = 0;
  if (!AllocateId(&state->nextGeometryId, &geometryId)) {
    return false;
  }
  const size_t pointCount = CountVectorPathPoints(path);
  auto source = CreatePathHostSource(path, path.getBounds(), path.getFillType(), true, pointCount);
  if (!state->sources.emplace(geometryId, std::move(source)).second) {
    return false;
  }
  AppendGeometryOp(state, geometryId, vector::Matrix{}, pointCount);
  return true;
}

bool CollectShapePath(const ShapePath* shapePath, CollectState* state) {
  if (shapePath == nullptr || state == nullptr) {
    return false;
  }
  const auto& path = shapePath->path();
  if (path.isEmpty() && !path.isInverseFillType()) {
    return true;
  }
  if (!IsFiniteVectorPath(path)) {
    return false;
  }
  Path sourcePath = path;
  if (shapePath->reversed()) {
    sourcePath.reverse();
  }
  const auto position = shapePath->position();
  if (!std::isfinite(position.x) || !std::isfinite(position.y)) {
    return false;
  }
  const vector::Matrix matrix = ToVectorMatrix(Matrix::MakeTrans(position.x, position.y));
  if (!IsFiniteMatrix(matrix)) {
    return false;
  }
  AppendShapePathKey(shapePath, &state->key, &state->keyPaths);
  uint64_t geometryId = 0;
  if (!AllocateId(&state->nextGeometryId, &geometryId)) {
    return false;
  }
  const size_t pointCount = CountVectorPathPoints(path);
  auto source = CreatePathHostSource(sourcePath, path.getBounds(), path.getFillType(),
                                     !shapePath->reversed(), pointCount);
  if (!state->sources.emplace(geometryId, std::move(source)).second) {
    return false;
  }
  AppendGeometryOp(state, geometryId, matrix, pointCount);
  return true;
}

bool CollectPolystar(const Polystar* polystar, CollectState* state) {
  if (polystar == nullptr || state == nullptr) {
    return false;
  }
  const auto geometry = ToPolystarGeometry(polystar);
  if (!evaluation::ValidatePolystarGeometry(geometry) ||
      !evaluation::ValidatePolystarDerivedGeometry(geometry)) {
    return false;
  }
  size_t pointCount = 0;
  if (!evaluation::ComputePolystarPointUpperBound(geometry, &pointCount)) {
    return false;
  }
  AppendPolystarKey(polystar, &state->key);
  uint64_t geometryId = 0;
  if (!AllocateId(&state->nextGeometryId, &geometryId)) {
    return false;
  }
  auto source = std::make_shared<HostSource>();
  source->kind = HostSource::Kind::Polystar;
  source->sourcePath = {};
  source->hasSourcePath = false;
  source->polystar = geometry;
  const auto position = polystar->position();
  const float radius = polystar->outerRadius();
  source->bounds =
      Rect::MakeXYWH(position.x - radius, position.y - radius, radius * 2.0f, radius * 2.0f);
  source->fillType = PathFillType::Winding;
  source->simplePath = false;
  source->parameterFailed = false;
  source->pointCount = pointCount;
  if (!state->sources.emplace(geometryId, std::move(source)).second) {
    return false;
  }
  AppendGeometryOp(state, geometryId, vector::Matrix{}, pointCount);
  return true;
}

bool CollectFillStyle(const FillStyle* fillStyle, CollectState* state) {
  if (fillStyle == nullptr || state == nullptr) {
    return false;
  }
  if (fillStyle->colorSource() == nullptr) {
    return true;
  }
  uint64_t styleId = 0;
  if (!AllocateId(&state->nextStyleId, &styleId)) {
    return false;
  }
  StyleSource source = {};
  source.fillStyle = fillStyle;
  if (!state->styleSources.emplace(styleId, source).second) {
    return false;
  }
  LayoutOp op = {};
  op.kind = LayoutOpKind::AddStyle;
  op.styleId = styleId;
  op.alpha = fillStyle->alpha();
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectStrokeStyle(const StrokeStyle* strokeStyle, CollectState* state) {
  if (strokeStyle == nullptr || state == nullptr) {
    return false;
  }
  if (strokeStyle->colorSource() == nullptr || strokeStyle->strokeWidth() <= 0.0f) {
    return true;
  }
  if (!std::isfinite(strokeStyle->strokeWidth())) {
    return false;
  }
  uint64_t styleId = 0;
  if (!AllocateId(&state->nextStyleId, &styleId)) {
    return false;
  }
  StyleSource source = {};
  source.strokeStyle = strokeStyle;
  if (!state->styleSources.emplace(styleId, source).second) {
    return false;
  }
  LayoutOp op = {};
  op.kind = LayoutOpKind::AddStyle;
  op.styleId = styleId;
  op.alpha = strokeStyle->alpha();
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectTrimPath(const TrimPath* trimPath, CollectState* state) {
  if (trimPath == nullptr || state == nullptr) {
    return false;
  }
  AppendTrimKey(trimPath, &state->key);
  uint64_t modifierId = 0;
  if (!AllocateId(&state->nextTrimId, &modifierId)) {
    return false;
  }
  LayoutOp op = {};
  op.kind = LayoutOpKind::Trim;
  op.start = trimPath->start();
  op.end = trimPath->end();
  op.offset = trimPath->offset();
  op.trimKind = trimPath->trimType() == TrimPathType::Continuous ? vector::TrimKind::Continuous
                                                                 : vector::TrimKind::Separate;
  op.modifierId = modifierId;
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectRepeater(const Repeater* repeater, CollectState* state) {
  if (repeater == nullptr || state == nullptr) {
    return false;
  }
  AppendRepeaterKey(repeater, &state->key);
  uint64_t repeaterId = 0;
  if (!AllocateId(&state->nextRepeaterId, &repeaterId)) {
    return false;
  }
  LayoutOp op = {};
  op.kind = LayoutOpKind::Repeat;
  op.repeatValues = ToRepeaterCopyValues(repeater);
  op.repeatOrder = repeater->order() == RepeaterOrder::BelowOriginal
                       ? evaluation::RepeaterOrder::BelowOriginal
                       : evaluation::RepeaterOrder::AboveOriginal;
  op.repeaterId = repeaterId;
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectScope(const std::vector<std::shared_ptr<VectorElement>>& elements, CollectState* state,
                  size_t depth) {
  if (state == nullptr) {
    return false;
  }
  for (const auto& element : elements) {
    if (element == nullptr || !element->enabled()) {
      continue;
    }
    switch (element->type()) {
      case VectorElement::Type::Rectangle:
        if (!CollectRectangle(static_cast<const Rectangle*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::Ellipse:
        if (!CollectEllipse(static_cast<const Ellipse*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::ShapePath:
        if (!CollectShapePath(static_cast<const ShapePath*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::Polystar:
        if (!CollectPolystar(static_cast<const Polystar*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::FillStyle:
        if (!CollectFillStyle(static_cast<const FillStyle*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::StrokeStyle:
        if (!CollectStrokeStyle(static_cast<const StrokeStyle*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::TrimPath:
        if (!CollectTrimPath(static_cast<const TrimPath*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::Repeater:
        if (!CollectRepeater(static_cast<const Repeater*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::VectorGroup: {
        if (depth >= evaluation::MaxVectorScopeDepth) {
          return false;
        }
        auto* group = static_cast<VectorGroup*>(element.get());
        const auto groupMatrix = ToVectorMatrix(group->getMatrix());
        if (!IsFiniteMatrix(groupMatrix) || !std::isfinite(group->alpha())) {
          return false;
        }
        AppendWord(&state->key, KEY_MARKER_GROUP);
        LayoutOp beginOp = {};
        beginOp.kind = LayoutOpKind::BeginGroup;
        beginOp.matrix = groupMatrix;
        beginOp.alpha = group->alpha();
        state->ops.push_back(std::move(beginOp));
        if (!CollectScope(group->elements(), state, depth + 1)) {
          return false;
        }
        LayoutOp endOp = {};
        endOp.kind = LayoutOpKind::EndGroup;
        state->ops.push_back(std::move(endOp));
        AppendWord(&state->key, KEY_MARKER_GROUP_END);
        break;
      }
      case VectorElement::Type::RoundCorner:
      case VectorElement::Type::MergePath:
      case VectorElement::Type::Text:
      case VectorElement::Type::TextPath:
      case VectorElement::Type::TextModifier:
      default:
        return false;
    }
  }
  return true;
}

class PolystarPathWriter final : public evaluation::PolystarPathWriter {
 public:
  explicit PolystarPathWriter(pk::SkPath* path) : path(path) {
  }

  void moveTo(float x, float y) override {
    if (!valid || path == nullptr || !std::isfinite(x) || !std::isfinite(y)) {
      valid = false;
      return;
    }
    path->moveTo(x, y);
    hasCurrent = true;
  }

  void lineTo(float x, float y) override {
    if (!valid || path == nullptr || !hasCurrent || !std::isfinite(x) || !std::isfinite(y)) {
      valid = false;
      return;
    }
    path->lineTo(x, y);
  }

  void cubicTo(float controlX1, float controlY1, float controlX2, float controlY2, float x,
               float y) override {
    if (!valid || path == nullptr || !hasCurrent || !std::isfinite(controlX1) ||
        !std::isfinite(controlY1) || !std::isfinite(controlX2) || !std::isfinite(controlY2) ||
        !std::isfinite(x) || !std::isfinite(y)) {
      valid = false;
      return;
    }
    path->cubicTo(controlX1, controlY1, controlX2, controlY2, x, y);
  }

  void close() override {
    if (!valid || path == nullptr || !hasCurrent) {
      valid = false;
      return;
    }
    path->close();
    hasCurrent = false;
  }

  bool ok() const {
    return valid;
  }

 private:
  pk::SkPath* path = nullptr;
  bool valid = true;
  bool hasCurrent = false;
};

size_t HashCombine(size_t seed, size_t value) {
  return seed ^ (value + static_cast<size_t>(0x9e3779b97f4a7c15ULL) + (seed << 6) + (seed >> 2));
}

size_t HashFloat(float value) {
  const float normalized = value == 0.0f ? 0.0f : value;
  return std::hash<float>{}(normalized);
}

struct RecipeKey final {
  vector::GeometryId geometryId = 0;
  std::vector<vector::TrimStep> trims = {};

  bool operator==(const RecipeKey& other) const {
    return geometryId == other.geometryId && TrimStepsEqual(trims, other.trims);
  }
};

struct RecipeKeyHash final {
  size_t operator()(const RecipeKey& key) const {
    size_t seed = std::hash<vector::GeometryId>{}(key.geometryId);
    for (const auto& step : key.trims) {
      seed = HashCombine(seed, std::hash<uint64_t>{}(step.modifierId));
      seed = HashCombine(seed, std::hash<unsigned int>{}(static_cast<unsigned int>(step.action)));
      seed = HashCombine(seed, std::hash<bool>{}(step.reverseInput));
      seed = HashCombine(seed, HashFloat(step.localStart));
      seed = HashCombine(seed, HashFloat(step.localEnd));
    }
    return seed;
  }
};

}  // namespace

struct VectorSharedRecipe final {
  std::shared_ptr<const HostSource> source = nullptr;
  vector::GeometryId geometryId = 0;
  std::vector<vector::TrimStep> trims = {};
  bool dropped = false;
  bool simplePath = false;
  Rect bounds = Rect::MakeEmpty();
  PathFillType fillType = PathFillType::Winding;
  std::shared_ptr<VectorSharedCounters> counters = nullptr;
  mutable std::once_flag materializeOnce = {};
  mutable bool pathFailed = false;
  mutable Path cachedPath = {};
  mutable std::once_flag measureOnce = {};
  mutable bool lengthFailed = false;
  mutable float cachedLength = 0.0f;

  void ComputePath() const;
  Path GetPath() const;
  void ComputeLength() const;
  bool MeasureLength(float* outLength) const;
};

namespace {

class RecipeStore final {
 public:
  explicit RecipeStore(std::shared_ptr<VectorSharedCounters> counters)
      : counters(std::move(counters)) {
  }

  void Import(const std::vector<std::shared_ptr<const VectorSharedRecipe>>& recipes) {
    for (const auto& recipe : recipes) {
      if (recipe == nullptr) {
        continue;
      }
      RecipeKey key = {};
      key.geometryId = recipe->geometryId;
      key.trims = recipe->trims;
      auto inserted = indices.emplace(std::move(key), ordered.size());
      if (inserted.second) {
        ordered.push_back(recipe);
      }
    }
  }

  std::shared_ptr<const VectorSharedRecipe> FindOrCreate(
      vector::GeometryId geometryId, const std::vector<vector::TrimStep>& trims, bool dropped,
      const std::shared_ptr<const HostSource>& source) {
    RecipeKey key = {};
    key.geometryId = geometryId;
    key.trims = trims;
    const auto found = indices.find(key);
    if (found != indices.end()) {
      return found->second < ordered.size() ? ordered[found->second] : nullptr;
    }
    if (source == nullptr || source->parameterFailed) {
      return nullptr;
    }
    auto recipe = std::make_shared<VectorSharedRecipe>();
    recipe->source = source;
    recipe->geometryId = geometryId;
    recipe->trims = trims;
    recipe->dropped = dropped || HasDropStep(trims);
    recipe->simplePath = source->simplePath && trims.empty();
    recipe->bounds = source->bounds;
    recipe->fillType = source->fillType;
    recipe->counters = counters;
    const size_t index = ordered.size();
    ordered.push_back(recipe);
    indices.emplace(std::move(key), index);
    return recipe;
  }

  std::vector<std::shared_ptr<const VectorSharedRecipe>> ReleaseRecipes() {
    indices.clear();
    return std::move(ordered);
  }

 private:
  std::shared_ptr<VectorSharedCounters> counters = nullptr;
  std::unordered_map<RecipeKey, size_t, RecipeKeyHash> indices = {};
  std::vector<std::shared_ptr<const VectorSharedRecipe>> ordered = {};
};

class VectorSharedPathProvider final : public PathProvider {
 public:
  VectorSharedPathProvider(std::shared_ptr<const VectorSharedRecipe> recipe, const Rect& bounds,
                           PathFillType fillType)
      : recipe(std::move(recipe)), shapeBounds(bounds), pathFillType(fillType) {
  }

  Path getPath() const override {
    if (recipe == nullptr) {
      return {};
    }
    return recipe->GetPath();
  }

  Rect getBounds() const override {
    if (recipe == nullptr) {
      return Rect::MakeEmpty();
    }
    return shapeBounds;
  }

  PathFillType fillType() const override {
    if (recipe == nullptr) {
      return PathFillType::Winding;
    }
    return pathFillType;
  }

 private:
  std::shared_ptr<const VectorSharedRecipe> recipe = nullptr;
  Rect shapeBounds = Rect::MakeEmpty();
  PathFillType pathFillType = PathFillType::Winding;
};

class HostGeometryEvaluator final : public vector::GeometryEvaluator {
 public:
  HostGeometryEvaluator(const SharedSourceMap* sources, RecipeStore* recipes)
      : sources(sources), recipes(recipes) {
  }

  bool measureLength(vector::GeometryId geometryId, const std::vector<vector::TrimStep>& trims,
                     float* outLength) const override {
    if (sources == nullptr || recipes == nullptr || outLength == nullptr) {
      return false;
    }
    const auto sourceIt = sources->find(geometryId);
    if (sourceIt == sources->end() || sourceIt->second == nullptr ||
        sourceIt->second->parameterFailed) {
      return false;
    }
    const bool dropped = HasDropStep(trims);
    auto recipe = recipes->FindOrCreate(geometryId, trims, dropped, sourceIt->second);
    if (recipe == nullptr) {
      return false;
    }
    return recipe->MeasureLength(outLength);
  }

 private:
  const SharedSourceMap* sources = nullptr;
  RecipeStore* recipes = nullptr;
};

bool ExecuteLayout(const std::vector<LayoutOp>& ops, const vector::GeometryEvaluator* evaluator,
                   vector::VectorLayoutResult* outResult) {
  if (evaluator == nullptr || outResult == nullptr) {
    return false;
  }
  vector::VectorLayout layout;
  for (const auto& op : ops) {
    vector::VectorStatus status = vector::VectorStatus::Ok;
    switch (op.kind) {
      case LayoutOpKind::AddGeometry:
        status = layout.addGeometry(op.geometryId, op.matrix, op.pointCount);
        break;
      case LayoutOpKind::AddStyle:
        status = layout.addStyle(vector::StyleToken{op.styleId, op.alpha});
        break;
      case LayoutOpKind::Trim:
        status =
            layout.trimPath(op.start, op.end, op.offset, op.trimKind, op.modifierId, evaluator);
        break;
      case LayoutOpKind::Repeat:
        status = layout.repeat(op.repeatValues, op.repeatOrder, op.repeaterId);
        break;
      case LayoutOpKind::BeginGroup:
        status = layout.beginGroup(op.matrix, op.alpha);
        break;
      case LayoutOpKind::EndGroup:
        status = layout.endGroup();
        break;
      default:
        return false;
    }
    if (status != vector::VectorStatus::Ok) {
      return false;
    }
  }
  auto result = layout.finish();
  if (!result.ok()) {
    return false;
  }
  *outResult = std::move(result);
  return true;
}

bool IsValidRepeaterOrder(evaluation::RepeaterOrder order) {
  return order == evaluation::RepeaterOrder::BelowOriginal ||
         order == evaluation::RepeaterOrder::AboveOriginal;
}

struct ResolvedBinding final {
  size_t geometryIndex = 0;
  vector::Matrix bindingMatrix = {};
};

struct ResolvedStyle final {
  vector::StyleId styleId = 0;
  float opacity = 1.0f;
  std::vector<ResolvedBinding> bindings = {};
};

struct ResolvedGeometry final {
  uint64_t instanceId = 0;
  vector::GeometryId geometryId = 0;
  std::vector<vector::TrimStep> trims = {};
  bool dropped = false;
  vector::Matrix matrix = {};
  std::vector<vector::RepeaterCopyStep> copies = {};
};

struct ResolvedEntries final {
  std::vector<ResolvedGeometry> geometries = {};
  std::vector<ResolvedStyle> styles = {};
};

struct TrailingRepeatExpander final {
  uint64_t repeaterId = 0;
  const std::unordered_map<uint64_t, size_t>* baseInstanceIndices = nullptr;
  const std::vector<vector::VectorGeometryEntry>* baseGeometries = nullptr;
  const std::vector<vector::VectorStyleEntry>* baseStyles = nullptr;
  std::vector<ResolvedGeometry>* geometries = nullptr;
  std::vector<ResolvedStyle>* styles = nullptr;
  uint64_t nextInstanceId = 1;
  bool failed = false;

  void visitCopy(const evaluation::RepeaterCopyResult& copy, size_t copyIndex) {
    if (failed) {
      return;
    }
    if (baseInstanceIndices == nullptr || baseGeometries == nullptr || baseStyles == nullptr ||
        geometries == nullptr || styles == nullptr) {
      failed = true;
      return;
    }
    const vector::Matrix repeatMatrix = {copy.pose.a, copy.pose.c, copy.pose.tx,
                                         copy.pose.b, copy.pose.d, copy.pose.ty};
    const size_t copyGeometryStart = geometries->size();
    if (baseGeometries->size() > geometries->max_size() - geometries->size()) {
      failed = true;
      return;
    }
    for (const auto& base : *baseGeometries) {
      const auto composed = vector::ComposeMatrix(repeatMatrix, base.matrix);
      if (!IsFiniteMatrix(composed) || nextInstanceId == std::numeric_limits<uint64_t>::max()) {
        failed = true;
        return;
      }
      ResolvedGeometry geometry = {};
      geometry.instanceId = nextInstanceId;
      nextInstanceId += 1;
      geometry.geometryId = base.geometryId;
      geometry.trims = base.trims;
      geometry.dropped = base.dropped;
      geometry.matrix = composed;
      if (base.copies.size() >= geometry.copies.max_size()) {
        failed = true;
        return;
      }
      geometry.copies.reserve(base.copies.size() + 1);
      geometry.copies.push_back({repeaterId, copyIndex});
      geometry.copies.insert(geometry.copies.end(), base.copies.begin(), base.copies.end());
      geometries->push_back(std::move(geometry));
    }
    for (const auto& baseStyle : *baseStyles) {
      const float opacity = baseStyle.opacity * copy.alpha;
      if (!std::isfinite(opacity) ||
          baseStyle.bindings.size() > ResolvedStyle{}.bindings.max_size()) {
        failed = true;
        return;
      }
      ResolvedStyle style = {};
      style.styleId = baseStyle.styleId;
      style.opacity = opacity;
      style.bindings.reserve(baseStyle.bindings.size());
      for (const auto& binding : baseStyle.bindings) {
        const auto found = baseInstanceIndices->find(binding.instanceId);
        if (found == baseInstanceIndices->end() || found->second >= baseGeometries->size()) {
          failed = true;
          return;
        }
        const size_t expandedIndex = copyGeometryStart + found->second;
        if (expandedIndex >= geometries->size()) {
          failed = true;
          return;
        }
        ResolvedBinding resolved = {};
        resolved.geometryIndex = expandedIndex;
        resolved.bindingMatrix = binding.bindingMatrix;
        style.bindings.push_back(std::move(resolved));
      }
      if (styles->size() >= styles->max_size()) {
        failed = true;
        return;
      }
      styles->push_back(std::move(style));
    }
  }
};

bool ResolveLayoutEntries(const vector::VectorLayoutResult& layoutResult,
                          ResolvedEntries* outEntries) {
  if (outEntries == nullptr) {
    return false;
  }
  outEntries->geometries.clear();
  outEntries->styles.clear();
  std::unordered_map<uint64_t, size_t> baseInstanceIndices = {};
  baseInstanceIndices.reserve(layoutResult.geometries.size());
  for (size_t index = 0; index < layoutResult.geometries.size(); ++index) {
    const auto& entry = layoutResult.geometries[index];
    if (entry.instanceId == 0 || !IsFiniteMatrix(entry.matrix)) {
      return false;
    }
    if (!baseInstanceIndices.emplace(entry.instanceId, index).second) {
      return false;
    }
  }
  for (const auto& style : layoutResult.styles) {
    if (!std::isfinite(style.opacity)) {
      return false;
    }
    for (const auto& binding : style.bindings) {
      if (!IsFiniteMatrix(binding.bindingMatrix)) {
        return false;
      }
    }
  }
  if (!layoutResult.hasTrailingRepeat) {
    outEntries->geometries.reserve(layoutResult.geometries.size());
    for (const auto& entry : layoutResult.geometries) {
      ResolvedGeometry geometry = {};
      geometry.instanceId = entry.instanceId;
      geometry.geometryId = entry.geometryId;
      geometry.trims = entry.trims;
      geometry.dropped = entry.dropped;
      geometry.matrix = entry.matrix;
      geometry.copies = entry.copies;
      outEntries->geometries.push_back(std::move(geometry));
    }
    outEntries->styles.reserve(layoutResult.styles.size());
    for (const auto& style : layoutResult.styles) {
      ResolvedStyle resolved = {};
      resolved.styleId = style.styleId;
      resolved.opacity = style.opacity;
      resolved.bindings.reserve(style.bindings.size());
      for (const auto& binding : style.bindings) {
        const auto found = baseInstanceIndices.find(binding.instanceId);
        if (found == baseInstanceIndices.end()) {
          return false;
        }
        ResolvedBinding bound = {};
        bound.geometryIndex = found->second;
        bound.bindingMatrix = binding.bindingMatrix;
        resolved.bindings.push_back(std::move(bound));
      }
      outEntries->styles.push_back(std::move(resolved));
    }
    return true;
  }
  const auto& trailing = layoutResult.trailingRepeat;
  if (!evaluation::RepeaterCopyValuesAreFinite(trailing.values) ||
      !IsValidRepeaterOrder(trailing.order)) {
    return false;
  }
  const auto copies =
      evaluation::ResolveRepeaterCopies(static_cast<double>(trailing.values.copies));
  if (copies.kind != evaluation::RepeaterCopiesKind::Positive || copies.count <= 0) {
    return false;
  }
  const size_t copyCount = static_cast<size_t>(copies.count);
  if (layoutResult.geometries.size() > outEntries->geometries.max_size() / copyCount ||
      layoutResult.styles.size() > outEntries->styles.max_size() / copyCount) {
    return false;
  }
  outEntries->geometries.reserve(layoutResult.geometries.size() * copyCount);
  outEntries->styles.reserve(layoutResult.styles.size() * copyCount);
  TrailingRepeatExpander expander = {};
  expander.repeaterId = trailing.repeaterId;
  expander.baseInstanceIndices = &baseInstanceIndices;
  expander.baseGeometries = &layoutResult.geometries;
  expander.baseStyles = &layoutResult.styles;
  expander.geometries = &outEntries->geometries;
  expander.styles = &outEntries->styles;
  evaluation::VisitRepeaterCopies(trailing.values, trailing.order, copies.count, &expander);
  return !expander.failed;
}

bool SlotMatches(const VectorSharedCache::Slot& slot, const ResolvedGeometry& geometry) {
  return slot.instanceId == geometry.instanceId && slot.geometryId == geometry.geometryId &&
         TrimStepsEqual(slot.trims, geometry.trims) &&
         RepeaterCopyStepsEqual(slot.copies, geometry.copies) && slot.recipe != nullptr &&
         slot.shape != nullptr;
}

bool AppendSharedGeometries(const std::vector<ResolvedGeometry>& resolved,
                            const SharedSourceMap& sources, RecipeStore* recipes,
                            const VectorSharedCache* previous,
                            std::vector<VectorSharedCache::Slot>* nextSlots,
                            size_t* shapeCacheMisses, std::vector<size_t>* contextIndices,
                            VectorContext* context) {
  if (recipes == nullptr || nextSlots == nullptr || shapeCacheMisses == nullptr ||
      contextIndices == nullptr || context == nullptr) {
    return false;
  }
  const bool canReusePrevious = previous != nullptr && previous->slots.size() == resolved.size();
  nextSlots->reserve(resolved.size());
  contextIndices->reserve(resolved.size());
  if (resolved.size() <= context->geometries.max_size() - context->geometries.size()) {
    context->geometries.reserve(context->geometries.size() + resolved.size());
  }
  for (size_t index = 0; index < resolved.size(); ++index) {
    const auto& entry = resolved[index];
    const auto sourceIt = sources.find(entry.geometryId);
    if (sourceIt == sources.end() || sourceIt->second == nullptr ||
        sourceIt->second->parameterFailed) {
      return false;
    }
    const auto& source = sourceIt->second;
    auto recipe = recipes->FindOrCreate(entry.geometryId, entry.trims, entry.dropped, source);
    if (recipe == nullptr) {
      return false;
    }
    const VectorSharedCache::Slot* cachedSlot = nullptr;
    if (canReusePrevious) {
      const auto& candidate = previous->slots[index];
      if (SlotMatches(candidate, entry)) {
        cachedSlot = &candidate;
      }
    }
    std::shared_ptr<Shape> shape = nullptr;
    std::shared_ptr<const VectorSharedRecipe> slotRecipe = nullptr;
    if (cachedSlot != nullptr) {
      shape = cachedSlot->shape;
      slotRecipe = cachedSlot->recipe;
    } else {
      ++(*shapeCacheMisses);
      slotRecipe = recipe;
      auto provider = std::make_shared<VectorSharedPathProvider>(slotRecipe, slotRecipe->bounds,
                                                                 slotRecipe->fillType);
      shape = std::make_shared<ProviderShape>(std::move(provider), slotRecipe->simplePath);
      if (shape == nullptr) {
        return false;
      }
    }
    auto geometry = std::make_unique<Geometry>();
    geometry->shape = shape;
    geometry->matrix = ToTGFXMatrix(entry.matrix);
    geometry->hasTrim = !entry.trims.empty();
    geometry->trimDropped = entry.dropped;
    contextIndices->push_back(context->geometries.size());
    context->geometries.push_back(std::move(geometry));
    VectorSharedCache::Slot slot = {};
    slot.instanceId = entry.instanceId;
    slot.geometryId = entry.geometryId;
    slot.trims = entry.trims;
    slot.copies = entry.copies;
    slot.recipe = std::move(slotRecipe);
    slot.shape = std::move(shape);
    nextSlots->push_back(std::move(slot));
  }
  return true;
}

struct ResolvedStyleSource final {
  std::shared_ptr<ColorSource> colorSource = nullptr;
  std::shared_ptr<Shader> shader = nullptr;
};

bool ResolveStyleSource(const StyleSource& source, ResolvedStyleSource* out) {
  if (out == nullptr) {
    return false;
  }
  const bool hasFill = source.fillStyle != nullptr;
  const bool hasStroke = source.strokeStyle != nullptr;
  if (hasFill == hasStroke) {
    return false;
  }
  out->colorSource = hasFill ? source.fillStyle->colorSource() : source.strokeStyle->colorSource();
  if (out->colorSource != nullptr) {
    out->shader = out->colorSource->getShader();
  }
  return true;
}

std::unique_ptr<Painter> CreateSharedPainter(const ResolvedStyle& style, const FillStyle* fillStyle,
                                             const StrokeStyle* strokeStyle,
                                             const std::shared_ptr<Shader>& shader,
                                             const std::shared_ptr<ColorSource>& colorSource) {
  if (fillStyle != nullptr) {
    return MakeFillPainter(shader, colorSource, ToPathFillType(fillStyle->fillRule()),
                           fillStyle->blendMode(), style.opacity, fillStyle->placement());
  }
  if (strokeStyle == nullptr) {
    return nullptr;
  }
  const Stroke stroke(strokeStyle->strokeWidth(), strokeStyle->lineCap(), strokeStyle->lineJoin(),
                      strokeStyle->miterLimit());
  std::shared_ptr<PathEffect> pathEffect = nullptr;
  if (!strokeStyle->dashes().empty()) {
    pathEffect = CreateDashPathEffect(strokeStyle->dashes(), strokeStyle->dashOffset(),
                                      strokeStyle->dashAdaptive(), stroke);
  }
  return MakeStrokePainter(shader, colorSource, stroke, strokeStyle->strokeAlign(),
                           std::move(pathEffect), strokeStyle->blendMode(), style.opacity,
                           strokeStyle->placement());
}

bool AppendSharedPainters(const std::vector<ResolvedStyle>& styles,
                          const StyleSourceMap& styleSources,
                          const std::vector<size_t>& geometryContextIndices,
                          VectorContext* context) {
  if (context == nullptr) {
    return false;
  }
  std::unordered_map<vector::StyleId, ResolvedStyleSource> resolvedSources = {};
  resolvedSources.reserve(styles.size());
  if (styles.size() <= context->painters.max_size() - context->painters.size()) {
    context->painters.reserve(context->painters.size() + styles.size());
  }
  for (const auto& style : styles) {
    const auto sourceIt = styleSources.find(style.styleId);
    if (sourceIt == styleSources.end()) {
      return false;
    }
    const FillStyle* fillStyle = sourceIt->second.fillStyle;
    const StrokeStyle* strokeStyle = sourceIt->second.strokeStyle;
    if ((fillStyle != nullptr) == (strokeStyle != nullptr)) {
      return false;
    }
    if (style.bindings.empty()) {
      continue;
    }
    auto resolvedIt = resolvedSources.find(style.styleId);
    if (resolvedIt == resolvedSources.end()) {
      ResolvedStyleSource resolved = {};
      if (!ResolveStyleSource(sourceIt->second, &resolved)) {
        return false;
      }
      resolvedIt = resolvedSources.emplace(style.styleId, std::move(resolved)).first;
    }
    const auto& resolved = resolvedIt->second;
    if (resolved.colorSource == nullptr || resolved.shader == nullptr) {
      continue;
    }
    auto painter =
        CreateSharedPainter(style, fillStyle, strokeStyle, resolved.shader, resolved.colorSource);
    if (painter == nullptr) {
      return false;
    }
    if (style.bindings.size() > painter->geometries.max_size() ||
        style.bindings.size() > painter->innerMatrices.max_size()) {
      return false;
    }
    painter->geometries.reserve(style.bindings.size());
    painter->innerMatrices.reserve(style.bindings.size());
    for (const auto& binding : style.bindings) {
      if (binding.geometryIndex >= geometryContextIndices.size()) {
        return false;
      }
      const size_t contextIndex = geometryContextIndices[binding.geometryIndex];
      if (contextIndex >= context->geometries.size() ||
          context->geometries[contextIndex] == nullptr) {
        return false;
      }
      painter->bindGeometry(context->geometries[contextIndex].get(),
                            ToTGFXMatrix(binding.bindingMatrix));
    }
    context->painters.push_back(std::move(painter));
  }
  return true;
}

void ClearVectorContext(VectorContext* context) {
  if (context == nullptr) {
    return;
  }
  context->geometries.clear();
  context->painters.clear();
}

bool FailEvaluation(VectorContext* context) {
  ClearVectorContext(context);
  return false;
}

}  // namespace

void VectorSharedRecipe::ComputePath() const {
  if (counters != nullptr) {
    counters->recipePathBuildCount.fetch_add(static_cast<size_t>(1));
  }
  if (source == nullptr || source->parameterFailed) {
    pathFailed = true;
    return;
  }
  Path path = {};
  if (source->kind == HostSource::Kind::Path) {
    if (!source->hasSourcePath) {
      pathFailed = true;
      return;
    }
    path = source->sourcePath;
  } else if (source->kind == HostSource::Kind::Polystar) {
    auto& skPath = PathRef::WriteAccess(path);
    PolystarPathWriter writer(&skPath);
    if (!evaluation::BuildPolystarOutline(source->polystar, &writer) || !writer.ok() ||
        !evaluation::detail::IsFinitePathData(skPath)) {
      pathFailed = true;
      return;
    }
    PathRef::UpdateShapeInfo(path);
  } else {
    pathFailed = true;
    return;
  }
  for (const auto& step : trims) {
    if (step.action == evaluation::TrimSlotAction::Keep) {
      continue;
    }
    if (step.action == evaluation::TrimSlotAction::Drop) {
      path = {};
      break;
    }
    if (step.action != evaluation::TrimSlotAction::Apply) {
      pathFailed = true;
      break;
    }
    if (step.reverseInput) {
      path.reverse();
    }
    Path trimmed = {};
    const auto result = TrimVectorPathByLength(path, step.localStart, step.localEnd, &trimmed);
    if (result == evaluation::TrimPathResult::Invalid) {
      pathFailed = true;
      break;
    }
    if (result == evaluation::TrimPathResult::Unchanged) {
      continue;
    }
    if (result == evaluation::TrimPathResult::Empty) {
      path = {};
      continue;
    }
    if (result == evaluation::TrimPathResult::Path) {
      path = std::move(trimmed);
      continue;
    }
    pathFailed = true;
    break;
  }
  if (pathFailed) {
    return;
  }
  cachedPath = std::move(path);
}

Path VectorSharedRecipe::GetPath() const {
  std::call_once(materializeOnce, &VectorSharedRecipe::ComputePath, this);
  return pathFailed ? Path{} : cachedPath;
}

void VectorSharedRecipe::ComputeLength() const {
  if (counters != nullptr) {
    counters->geometryMeasureCount.fetch_add(static_cast<size_t>(1));
  }
  const Path path = GetPath();
  if (pathFailed) {
    lengthFailed = true;
    return;
  }
  float length = 0.0f;
  if (!MeasureVectorPathLength(path, &length) || !std::isfinite(length) || length < 0.0f) {
    lengthFailed = true;
    return;
  }
  cachedLength = length;
}

bool VectorSharedRecipe::MeasureLength(float* outLength) const {
  if (outLength == nullptr) {
    return false;
  }
  std::call_once(measureOnce, &VectorSharedRecipe::ComputeLength, this);
  if (lengthFailed) {
    return false;
  }
  *outLength = cachedLength;
  return true;
}

bool TryEvaluateVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                             std::shared_ptr<VectorSharedCache>* cache, VectorContext* context) {
  if (cache == nullptr || context == nullptr) {
    return FailEvaluation(context);
  }
  CollectState collected = {};
  if (!CollectScope(elements, &collected, 0)) {
    return FailEvaluation(context);
  }
  auto previousCache = *cache;
  const bool keyMatches = previousCache != nullptr && previousCache->key == collected.key &&
                          previousCache->keyPaths == collected.keyPaths;
  const VectorSharedCache* previous = keyMatches ? previousCache.get() : nullptr;
  auto counters = previousCache != nullptr && previousCache->counters != nullptr
                      ? previousCache->counters
                      : std::make_shared<VectorSharedCounters>();
  RecipeStore recipes(counters);
  if (previous != nullptr) {
    recipes.Import(previous->recipes);
  }
  HostGeometryEvaluator evaluator(&collected.sources, &recipes);
  vector::VectorLayoutResult layoutResult = {};
  if (!ExecuteLayout(collected.ops, &evaluator, &layoutResult)) {
    return FailEvaluation(context);
  }
  ResolvedEntries resolved = {};
  if (!ResolveLayoutEntries(layoutResult, &resolved)) {
    return FailEvaluation(context);
  }
  std::vector<VectorSharedCache::Slot> nextSlots = {};
  size_t shapeCacheMisses = previousCache != nullptr ? previousCache->shapeCacheMisses : 0;
  std::vector<size_t> contextGeometryIndices = {};
  if (!AppendSharedGeometries(resolved.geometries, collected.sources, &recipes, previous,
                              &nextSlots, &shapeCacheMisses, &contextGeometryIndices, context)) {
    return FailEvaluation(context);
  }
  if (!AppendSharedPainters(resolved.styles, collected.styleSources, contextGeometryIndices,
                            context)) {
    return FailEvaluation(context);
  }
  auto nextCache = std::make_shared<VectorSharedCache>();
  nextCache->key = std::move(collected.key);
  nextCache->keyPaths = std::move(collected.keyPaths);
  nextCache->slots = std::move(nextSlots);
  nextCache->recipes = recipes.ReleaseRecipes();
  nextCache->counters = counters;
  nextCache->shapeCacheMisses = shapeCacheMisses;
  *cache = std::move(nextCache);
  return true;
}

}  // namespace tgfx
