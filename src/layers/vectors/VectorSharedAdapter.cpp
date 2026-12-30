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
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "Painter.h"
#include "VectorContext.h"
#include "core/PolystarGeometry.h"
#include "core/VectorPathTrim.h"
#include "core/shapes/ProviderShape.h"
#include "core/utils/Log.h"
#include "core/utils/MathExtra.h"
#include "core/utils/ShapeUtils.h"
#include "layers/DashEffect.h"
#include "tgfx/core/PathProvider.h"
#include "tgfx/core/Stroke.h"
#include "tgfx/layers/LayerRecorder.h"
#include "tgfx/layers/vectors/Ellipse.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/MergePath.h"
#include "tgfx/layers/vectors/Polystar.h"
#include "tgfx/layers/vectors/Rectangle.h"
#include "tgfx/layers/vectors/Repeater.h"
#include "tgfx/layers/vectors/RoundCorner.h"
#include "tgfx/layers/vectors/ShapePath.h"
#include "tgfx/layers/vectors/StrokeStyle.h"
#include "tgfx/layers/vectors/Text.h"
#include "tgfx/layers/vectors/TextModifier.h"
#include "tgfx/layers/vectors/TextPath.h"
#include "tgfx/layers/vectors/TextSelector.h"
#include "tgfx/layers/vectors/TrimPath.h"
#include "tgfx/layers/vectors/VectorGroup.h"
#include "vector/RepeaterGeometry.h"
#include "vector/TrimPathPlan.h"
#include "vector/VectorScope.h"

namespace tgfx {

class VectorSharedElementHost final {
 public:
  static void Apply(VectorElement* element, VectorContext* context) {
    if (element == nullptr || context == nullptr) {
      return;
    }
    element->apply(context);
  }
};

struct HostSource final {
  std::shared_ptr<const Geometry> geometry = nullptr;
  vector::GeometryRole role = vector::GeometryRole::Shape;
  Rect bounds = Rect::MakeEmpty();
  bool simplePath = false;
  bool parameterFailed = false;
  size_t pointCount = 0;
};

namespace {

// The cache key records local geometry, modifiers and group boundaries. Paint values, group/copy
// transforms and group/copy alpha stay out unless a merge or text placement modifier consumes the
// slot matrices, so paint-only and pose-only changes keep reusing cached Shape and recipe
// instances.
static constexpr uint64_t KEY_MARKER_POLYSTAR = 1;
static constexpr uint64_t KEY_MARKER_TRIM = 2;
static constexpr uint64_t KEY_MARKER_REPEATER = 3;
static constexpr uint64_t KEY_MARKER_GROUP = 4;
static constexpr uint64_t KEY_MARKER_GROUP_END = 5;
static constexpr uint64_t KEY_MARKER_RECTANGLE = 6;
static constexpr uint64_t KEY_MARKER_ELLIPSE = 7;
static constexpr uint64_t KEY_MARKER_SHAPEPATH = 8;
static constexpr uint64_t KEY_MARKER_ROUNDCORNER = 9;
static constexpr uint64_t KEY_MARKER_MERGEPATH = 10;
static constexpr uint64_t KEY_MARKER_TEXT = 11;
static constexpr uint64_t KEY_MARKER_TEXTPATH = 12;
static constexpr uint64_t KEY_MARKER_TEXTMODIFIER = 13;
static constexpr uint64_t KEY_MARKER_TRANSFORMS = 14;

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

void AppendPointKey(const Point& point, std::vector<uint64_t>* key) {
  AppendFloat(key, point.x);
  AppendFloat(key, point.y);
}

void AppendRectangleKey(const Rectangle* rectangle, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_RECTANGLE);
  AppendPointKey(rectangle->position(), key);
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
  AppendPointKey(ellipse->position(), key);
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
  AppendPointKey(polystar->position(), key);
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

void AppendRoundCornerKey(const RoundCorner* roundCorner, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_ROUNDCORNER);
  AppendFloat(key, roundCorner->radius());
}

void AppendMergePathKey(const MergePath* mergePath, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_MERGEPATH);
  AppendWord(key, static_cast<uint64_t>(mergePath->mode()));
}

void AppendTextKey(const Text* text, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_TEXT);
  const auto textBlob = text->textBlob();
  AppendWord(key, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(textBlob.get())));
  const auto& anchors = text->anchors();
  AppendWord(key, static_cast<uint64_t>(anchors.size()));
  for (const auto& anchor : anchors) {
    AppendPointKey(anchor, key);
  }
}

void AppendTextPathKey(const TextPath* textPath, std::vector<uint64_t>* key,
                       std::vector<Path>* keyPaths) {
  AppendWord(key, KEY_MARKER_TEXTPATH);
  keyPaths->push_back(textPath->path());
  AppendPointKey(textPath->baselineOrigin(), key);
  AppendFloat(key, textPath->baselineAngle());
  AppendFloat(key, textPath->firstMargin());
  AppendFloat(key, textPath->lastMargin());
  AppendBool(key, textPath->perpendicular());
  AppendBool(key, textPath->reversed());
  AppendBool(key, textPath->forceAlignment());
}

void AppendOptionalColorKey(std::vector<uint64_t>* key, const std::optional<Color>& value) {
  AppendBool(key, value.has_value());
  if (!value.has_value()) {
    return;
  }
  AppendFloat(key, value->red);
  AppendFloat(key, value->green);
  AppendFloat(key, value->blue);
  AppendFloat(key, value->alpha);
}

void AppendOptionalFloatKey(std::vector<uint64_t>* key, const std::optional<float>& value) {
  AppendBool(key, value.has_value());
  if (value.has_value()) {
    AppendFloat(key, *value);
  }
}

// TextSelector exposes only mode() and weight() on the base class, and RTTI is unavailable on
// some build targets, so concrete selector state cannot be queried here. Every non-empty selector
// list appends a fresh nonce so a layer using selectors rebuilds slots instead of risking stale
// selector state.
uint64_t NextOpaqueSelectorNonce() {
  static std::atomic<uint64_t> counter{1};
  uint64_t value = counter.fetch_add(1, std::memory_order_relaxed);
  if (value == 0) {
    value = counter.fetch_add(1, std::memory_order_relaxed);
  }
  return value;
}

void AppendTextModifierKey(const TextModifier* textModifier, std::vector<uint64_t>* key) {
  AppendWord(key, KEY_MARKER_TEXTMODIFIER);
  AppendPointKey(textModifier->anchor(), key);
  AppendPointKey(textModifier->position(), key);
  AppendPointKey(textModifier->scale(), key);
  AppendFloat(key, textModifier->skew());
  AppendFloat(key, textModifier->skewAxis());
  AppendFloat(key, textModifier->rotation());
  AppendFloat(key, textModifier->alpha());
  AppendOptionalColorKey(key, textModifier->fillColor());
  AppendOptionalColorKey(key, textModifier->strokeColor());
  AppendOptionalFloatKey(key, textModifier->strokeWidth());
  const auto& selectors = textModifier->selectors();
  AppendWord(key, static_cast<uint64_t>(selectors.size()));
  for (const auto& selector : selectors) {
    if (selector == nullptr) {
      AppendWord(key, 0);
      continue;
    }
    AppendWord(key, 1);
    AppendWord(key, static_cast<uint64_t>(selector->mode()));
    AppendFloat(key, selector->weight());
  }
  if (!selectors.empty()) {
    AppendWord(key, NextOpaqueSelectorNonce());
  }
}

void AppendVectorMatrixFields(const vector::Matrix& matrix, std::vector<uint64_t>* out) {
  AppendFloat(out, matrix.scaleX);
  AppendFloat(out, matrix.skewX);
  AppendFloat(out, matrix.translateX);
  AppendFloat(out, matrix.skewY);
  AppendFloat(out, matrix.scaleY);
  AppendFloat(out, matrix.translateY);
}

void AppendRepeaterTransformFields(const evaluation::RepeaterCopyValues& values,
                                   std::vector<uint64_t>* out) {
  AppendFloat(out, values.anchorX);
  AppendFloat(out, values.anchorY);
  AppendFloat(out, values.positionX);
  AppendFloat(out, values.positionY);
  AppendFloat(out, values.rotation);
  AppendFloat(out, values.scaleX);
  AppendFloat(out, values.scaleY);
}

// MergePath and TextPath consume input matrices, so their key captures the element, group and
// repeater transforms already applied to slots in the current scope.
void AppendTransformSnapshot(std::vector<uint64_t>* key, const std::vector<uint64_t>& transforms) {
  AppendWord(key, KEY_MARKER_TRANSFORMS);
  AppendWord(key, static_cast<uint64_t>(transforms.size()));
  for (const auto value : transforms) {
    AppendWord(key, value);
  }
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
  RoundCorner,
  MergePath,
  TextPath,
  TextModifier,
  ConvertTextToShape,
};

struct LayoutOp final {
  LayoutOpKind kind = LayoutOpKind::AddGeometry;
  vector::GeometryId geometryId = 0;
  vector::GeometryRole role = vector::GeometryRole::Shape;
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
  VectorElement* element = nullptr;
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
  uint64_t nextModifierId = 1;
  uint64_t nextRepeaterId = 1;
};

Rect ComputeTextGeometryBounds(const Geometry& geometry) {
  if (geometry.textBlob != nullptr) {
    return geometry.textBlob->getBounds();
  }
  if (geometry.glyphs.empty()) {
    return Rect::MakeEmpty();
  }
  auto cloned = geometry.clone();
  if (cloned == nullptr) {
    return Rect::MakeEmpty();
  }
  auto shape = cloned->getShape();
  if (shape == nullptr) {
    return Rect::MakeEmpty();
  }
  return shape->getBounds();
}

std::shared_ptr<const HostSource> CreateGeometryHostSource(std::unique_ptr<Geometry> geometry,
                                                           vector::GeometryRole role,
                                                           size_t pointCount) {
  if (geometry == nullptr) {
    return nullptr;
  }
  auto source = std::make_shared<HostSource>();
  source->geometry = std::move(geometry);
  source->role = role;
  source->pointCount = pointCount;
  source->parameterFailed = false;
  const auto& shape = source->geometry->shape;
  if (shape != nullptr) {
    source->bounds = shape->getBounds();
    source->simplePath = shape->isSimplePath();
  } else if (source->geometry->hasText()) {
    source->bounds = ComputeTextGeometryBounds(*source->geometry);
    source->simplePath = false;
  } else {
    source->bounds = Rect::MakeEmpty();
    source->simplePath = false;
  }
  return source;
}

void AppendGeometryOp(CollectState* state, vector::GeometryId geometryId,
                      const vector::Matrix& matrix, size_t pointCount, vector::GeometryRole role) {
  LayoutOp op = {};
  op.kind = LayoutOpKind::AddGeometry;
  op.geometryId = geometryId;
  op.role = role;
  op.matrix = matrix;
  op.pointCount = pointCount;
  state->ops.push_back(std::move(op));
}

bool ExtractElementGeometry(VectorElement* element, std::unique_ptr<Geometry>* outGeometry,
                            vector::Matrix* outMatrix) {
  if (element == nullptr || outGeometry == nullptr || outMatrix == nullptr) {
    return false;
  }
  outGeometry->reset();
  VectorContext context = {};
  VectorSharedElementHost::Apply(element, &context);
  if (context.geometries.empty()) {
    return true;
  }
  if (context.geometries.size() != 1 || context.geometries[0] == nullptr) {
    return false;
  }
  auto geometry = std::move(context.geometries[0]);
  const auto matrix = ToVectorMatrix(geometry->matrix);
  if (!IsFiniteMatrix(matrix)) {
    return false;
  }
  geometry->matrix = Matrix::I();
  geometry->hasTrim = false;
  geometry->trimDropped = false;
  *outGeometry = std::move(geometry);
  *outMatrix = matrix;
  return true;
}

bool ExtractShapeElementGeometry(VectorElement* element, std::unique_ptr<Geometry>* outGeometry,
                                 vector::Matrix* outMatrix, size_t* outPointCount) {
  if (outGeometry == nullptr || outMatrix == nullptr || outPointCount == nullptr) {
    return false;
  }
  if (!ExtractElementGeometry(element, outGeometry, outMatrix)) {
    return false;
  }
  if (*outGeometry == nullptr) {
    return true;
  }
  const auto& shape = (*outGeometry)->shape;
  if (shape == nullptr) {
    return false;
  }
  const Path path = shape->getPath();
  if (!IsFiniteVectorPath(path)) {
    return false;
  }
  *outPointCount = CountVectorPathPoints(path);
  return true;
}

bool RegisterElementGeometry(CollectState* state, std::unique_ptr<Geometry> geometry,
                             const vector::Matrix& matrix, vector::GeometryRole role,
                             size_t pointCount, std::vector<uint64_t>* scopeTransforms) {
  if (state == nullptr || geometry == nullptr) {
    return false;
  }
  uint64_t geometryId = 0;
  if (!AllocateId(&state->nextGeometryId, &geometryId)) {
    return false;
  }
  auto source = CreateGeometryHostSource(std::move(geometry), role, pointCount);
  if (source == nullptr) {
    return false;
  }
  if (!state->sources.emplace(geometryId, std::move(source)).second) {
    return false;
  }
  AppendGeometryOp(state, geometryId, matrix, pointCount, role);
  if (scopeTransforms != nullptr) {
    AppendVectorMatrixFields(matrix, scopeTransforms);
  }
  return true;
}

bool CollectRectangle(Rectangle* rectangle, CollectState* state,
                      std::vector<uint64_t>* scopeTransforms) {
  if (rectangle == nullptr || state == nullptr) {
    return false;
  }
  std::unique_ptr<Geometry> geometry = nullptr;
  vector::Matrix matrix = {};
  size_t pointCount = 0;
  if (!ExtractShapeElementGeometry(rectangle, &geometry, &matrix, &pointCount)) {
    return false;
  }
  if (geometry == nullptr) {
    return true;
  }
  AppendRectangleKey(rectangle, &state->key);
  return RegisterElementGeometry(state, std::move(geometry), matrix, vector::GeometryRole::Shape,
                                 pointCount, scopeTransforms);
}

bool CollectEllipse(Ellipse* ellipse, CollectState* state, std::vector<uint64_t>* scopeTransforms) {
  if (ellipse == nullptr || state == nullptr) {
    return false;
  }
  std::unique_ptr<Geometry> geometry = nullptr;
  vector::Matrix matrix = {};
  size_t pointCount = 0;
  if (!ExtractShapeElementGeometry(ellipse, &geometry, &matrix, &pointCount)) {
    return false;
  }
  if (geometry == nullptr) {
    return true;
  }
  AppendEllipseKey(ellipse, &state->key);
  return RegisterElementGeometry(state, std::move(geometry), matrix, vector::GeometryRole::Shape,
                                 pointCount, scopeTransforms);
}

bool CollectShapePath(ShapePath* shapePath, CollectState* state,
                      std::vector<uint64_t>* scopeTransforms) {
  if (shapePath == nullptr || state == nullptr) {
    return false;
  }
  std::unique_ptr<Geometry> geometry = nullptr;
  vector::Matrix matrix = {};
  size_t pointCount = 0;
  if (!ExtractShapeElementGeometry(shapePath, &geometry, &matrix, &pointCount)) {
    return false;
  }
  if (geometry == nullptr) {
    return true;
  }
  AppendShapePathKey(shapePath, &state->key, &state->keyPaths);
  return RegisterElementGeometry(state, std::move(geometry), matrix, vector::GeometryRole::Shape,
                                 pointCount, scopeTransforms);
}

bool CollectPolystar(Polystar* polystar, CollectState* state,
                     std::vector<uint64_t>* scopeTransforms) {
  if (polystar == nullptr || state == nullptr) {
    return false;
  }
  const auto geometryParams = ToPolystarGeometry(polystar);
  if (!evaluation::ValidatePolystarGeometry(geometryParams) ||
      !evaluation::ValidatePolystarDerivedGeometry(geometryParams)) {
    return false;
  }
  size_t pointCount = 0;
  if (!evaluation::ComputePolystarPointUpperBound(geometryParams, &pointCount)) {
    return false;
  }
  std::unique_ptr<Geometry> geometry = nullptr;
  vector::Matrix matrix = {};
  if (!ExtractElementGeometry(polystar, &geometry, &matrix)) {
    return false;
  }
  if (geometry == nullptr) {
    return true;
  }
  if (geometry->shape == nullptr) {
    return false;
  }
  AppendPolystarKey(polystar, &state->key);
  return RegisterElementGeometry(state, std::move(geometry), matrix, vector::GeometryRole::Shape,
                                 pointCount, scopeTransforms);
}

bool CollectText(Text* text, CollectState* state, std::vector<uint64_t>* scopeTransforms) {
  if (text == nullptr || state == nullptr) {
    return false;
  }
  AppendTextKey(text, &state->key);
  std::unique_ptr<Geometry> geometry = nullptr;
  vector::Matrix matrix = {};
  if (!ExtractElementGeometry(text, &geometry, &matrix)) {
    return false;
  }
  if (geometry == nullptr) {
    return true;
  }
  return RegisterElementGeometry(state, std::move(geometry), matrix, vector::GeometryRole::Text, 0,
                                 scopeTransforms);
}

bool CollectFillStyle(FillStyle* fillStyle, CollectState* state) {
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

bool CollectStrokeStyle(StrokeStyle* strokeStyle, CollectState* state) {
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

bool CollectTrimPath(TrimPath* trimPath, CollectState* state) {
  if (trimPath == nullptr || state == nullptr) {
    return false;
  }
  AppendTrimKey(trimPath, &state->key);
  uint64_t modifierId = 0;
  if (!AllocateId(&state->nextModifierId, &modifierId)) {
    return false;
  }
  const float rangeOffset = trimPath->offset() / 360.0f;
  const float rangeStart = trimPath->start() + rangeOffset;
  const float rangeEnd = trimPath->end() + rangeOffset;
  const bool fullRange =
      std::isfinite(rangeOffset) && std::isfinite(rangeStart) && std::isfinite(rangeEnd) &&
      evaluation::ClassifyTrimRange(rangeStart, rangeEnd) == evaluation::TrimRangeClass::Unchanged;
  LayoutOp op = {};
  op.modifierId = modifierId;
  if (fullRange) {
    // A full trim range leaves shape outlines unchanged, while the element path still converts
    // text slots to shape outlines.
    op.kind = LayoutOpKind::ConvertTextToShape;
  } else {
    op.kind = LayoutOpKind::Trim;
    op.start = trimPath->start();
    op.end = trimPath->end();
    op.offset = trimPath->offset();
    op.trimKind = trimPath->trimType() == TrimPathType::Continuous ? vector::TrimKind::Continuous
                                                                   : vector::TrimKind::Separate;
  }
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectRepeater(Repeater* repeater, CollectState* state,
                     std::vector<uint64_t>* scopeTransforms) {
  if (repeater == nullptr || state == nullptr || scopeTransforms == nullptr) {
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
  AppendRepeaterTransformFields(op.repeatValues, scopeTransforms);
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectRoundCorner(RoundCorner* roundCorner, CollectState* state) {
  if (roundCorner == nullptr || state == nullptr) {
    return false;
  }
  AppendRoundCornerKey(roundCorner, &state->key);
  uint64_t modifierId = 0;
  if (!AllocateId(&state->nextModifierId, &modifierId)) {
    return false;
  }
  LayoutOp op = {};
  op.kind = LayoutOpKind::RoundCorner;
  op.modifierId = modifierId;
  op.element = roundCorner;
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectMergePath(MergePath* mergePath, CollectState* state,
                      const std::vector<uint64_t>& scopeTransforms) {
  if (mergePath == nullptr || state == nullptr) {
    return false;
  }
  AppendMergePathKey(mergePath, &state->key);
  AppendTransformSnapshot(&state->key, scopeTransforms);
  uint64_t modifierId = 0;
  if (!AllocateId(&state->nextModifierId, &modifierId)) {
    return false;
  }
  LayoutOp op = {};
  op.kind = LayoutOpKind::MergePath;
  op.modifierId = modifierId;
  op.element = mergePath;
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectTextPath(TextPath* textPath, CollectState* state,
                     const std::vector<uint64_t>& scopeTransforms) {
  if (textPath == nullptr || state == nullptr) {
    return false;
  }
  AppendTextPathKey(textPath, &state->key, &state->keyPaths);
  AppendTransformSnapshot(&state->key, scopeTransforms);
  uint64_t modifierId = 0;
  if (!AllocateId(&state->nextModifierId, &modifierId)) {
    return false;
  }
  LayoutOp op = {};
  op.kind = LayoutOpKind::TextPath;
  op.modifierId = modifierId;
  op.element = textPath;
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectTextModifier(TextModifier* textModifier, CollectState* state) {
  if (textModifier == nullptr || state == nullptr) {
    return false;
  }
  AppendTextModifierKey(textModifier, &state->key);
  uint64_t modifierId = 0;
  if (!AllocateId(&state->nextModifierId, &modifierId)) {
    return false;
  }
  LayoutOp op = {};
  op.kind = LayoutOpKind::TextModifier;
  op.modifierId = modifierId;
  op.element = textModifier;
  state->ops.push_back(std::move(op));
  return true;
}

bool CollectScope(const std::vector<std::shared_ptr<VectorElement>>& elements, CollectState* state,
                  size_t depth, std::vector<uint64_t>* scopeTransforms) {
  if (state == nullptr || scopeTransforms == nullptr) {
    return false;
  }
  for (const auto& element : elements) {
    if (element == nullptr || !element->enabled()) {
      continue;
    }
    switch (element->type()) {
      case VectorElement::Type::Rectangle:
        if (!CollectRectangle(static_cast<Rectangle*>(element.get()), state, scopeTransforms)) {
          return false;
        }
        break;
      case VectorElement::Type::Ellipse:
        if (!CollectEllipse(static_cast<Ellipse*>(element.get()), state, scopeTransforms)) {
          return false;
        }
        break;
      case VectorElement::Type::ShapePath:
        if (!CollectShapePath(static_cast<ShapePath*>(element.get()), state, scopeTransforms)) {
          return false;
        }
        break;
      case VectorElement::Type::Polystar:
        if (!CollectPolystar(static_cast<Polystar*>(element.get()), state, scopeTransforms)) {
          return false;
        }
        break;
      case VectorElement::Type::Text:
        if (!CollectText(static_cast<Text*>(element.get()), state, scopeTransforms)) {
          return false;
        }
        break;
      case VectorElement::Type::FillStyle:
        if (!CollectFillStyle(static_cast<FillStyle*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::StrokeStyle:
        if (!CollectStrokeStyle(static_cast<StrokeStyle*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::TrimPath:
        if (!CollectTrimPath(static_cast<TrimPath*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::RoundCorner:
        if (!CollectRoundCorner(static_cast<RoundCorner*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::MergePath:
        if (!CollectMergePath(static_cast<MergePath*>(element.get()), state, *scopeTransforms)) {
          return false;
        }
        break;
      case VectorElement::Type::TextPath:
        if (!CollectTextPath(static_cast<TextPath*>(element.get()), state, *scopeTransforms)) {
          return false;
        }
        break;
      case VectorElement::Type::TextModifier:
        if (!CollectTextModifier(static_cast<TextModifier*>(element.get()), state)) {
          return false;
        }
        break;
      case VectorElement::Type::Repeater:
        if (!CollectRepeater(static_cast<Repeater*>(element.get()), state, scopeTransforms)) {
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
        std::vector<uint64_t> childTransforms = {};
        if (!CollectScope(group->elements(), state, depth + 1, &childTransforms)) {
          return false;
        }
        scopeTransforms->insert(scopeTransforms->end(), childTransforms.begin(),
                                childTransforms.end());
        AppendVectorMatrixFields(groupMatrix, scopeTransforms);
        LayoutOp endOp = {};
        endOp.kind = LayoutOpKind::EndGroup;
        state->ops.push_back(std::move(endOp));
        AppendWord(&state->key, KEY_MARKER_GROUP_END);
        break;
      }
      default:
        return false;
    }
  }
  return true;
}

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
  std::shared_ptr<VectorSharedCounters> counters = nullptr;
  mutable std::once_flag materializeOnce = {};
  mutable bool pathFailed = false;
  mutable Path cachedPath = {};
  mutable std::once_flag measureOnce = {};
  mutable bool lengthFailed = false;
  mutable float cachedLength = 0.0f;

  void ComputePath() const;
  Path GetPath() const;
  Path GetPath(float resolutionScale) const;
  PathFillType GetFillType() const;
  void ComputeLength() const;
  bool MeasureLength(float* outLength) const;

 private:
  Path ApplyTrims(Path path, bool* failed) const;
};

namespace {

class RecipeStore final {
 public:
  explicit RecipeStore(std::shared_ptr<VectorSharedCounters> counters)
      : counters(std::move(counters)) {
  }

  void Import(const std::vector<std::shared_ptr<const VectorSharedRecipe>>& recipes,
              const SharedSourceMap* currentSources) {
    for (const auto& recipe : recipes) {
      if (recipe == nullptr) {
        continue;
      }
      RecipeKey key = {};
      key.geometryId = recipe->geometryId;
      key.trims = recipe->trims;
      if (currentSources != nullptr) {
        // Only a native Shape can prove that the local outline is unchanged across a layer edit.
        // Derived ids are assigned later; text and derived geometry keep whole-key invalidation.
        const auto sourceIt = currentSources->find(key.geometryId);
        if (sourceIt == currentSources->end() || recipe->source == nullptr ||
            recipe->source->role != vector::GeometryRole::Shape ||
            sourceIt->second->role != vector::GeometryRole::Shape ||
            recipe->source->geometry->shape == nullptr ||
            recipe->source->geometry->shape != sourceIt->second->geometry->shape) {
          continue;
        }
      }
      candidates.emplace(std::move(key), recipe);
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
    const auto candidate = candidates.find(key);
    if (candidate != candidates.end() &&
        candidate->second->dropped == (dropped || HasDropStep(trims))) {
      indices.emplace(std::move(key), ordered.size());
      ordered.push_back(candidate->second);
      return candidate->second;
    }
    auto recipe = std::make_shared<VectorSharedRecipe>();
    recipe->source = source;
    recipe->geometryId = geometryId;
    recipe->trims = trims;
    recipe->dropped = dropped || HasDropStep(trims);
    recipe->simplePath = source->simplePath && trims.empty();
    recipe->bounds = source->bounds;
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
  std::unordered_map<RecipeKey, std::shared_ptr<const VectorSharedRecipe>, RecipeKeyHash>
      candidates = {};
  std::vector<std::shared_ptr<const VectorSharedRecipe>> ordered = {};
};

class VectorSharedPathProvider final : public PathProvider {
 public:
  explicit VectorSharedPathProvider(std::shared_ptr<const VectorSharedRecipe> recipe)
      : recipe(std::move(recipe)) {
  }

  Path getPath() const override {
    if (recipe == nullptr) {
      return {};
    }
    return recipe->GetPath();
  }

  Path getPathForResolution(float resolutionScale) const override {
    if (recipe == nullptr) {
      return {};
    }
    return recipe->GetPath(resolutionScale);
  }

  Rect getBounds() const override {
    if (recipe == nullptr) {
      return Rect::MakeEmpty();
    }
    return recipe->bounds;
  }

  PathFillType fillType() const override {
    if (recipe == nullptr) {
      return PathFillType::Winding;
    }
    return recipe->GetFillType();
  }

 private:
  std::shared_ptr<const VectorSharedRecipe> recipe = nullptr;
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

struct ModifierEvaluationContext final {
  SharedSourceMap* sources = nullptr;
  RecipeStore* recipes = nullptr;
  uint64_t* nextGeometryId = nullptr;
};

bool GlyphFieldsEqual(const Glyph& left, const Glyph& right) {
  return left.glyphID == right.glyphID && left.font == right.font && left.anchor == right.anchor &&
         left.matrix == right.matrix && left.style == right.style;
}

bool GeometryContentEqual(const Geometry& left, const Geometry& right) {
  if (left.shape != right.shape || left.textBlob != right.textBlob || left.matrix != right.matrix ||
      left.textAnchors != right.textAnchors || left.glyphs.size() != right.glyphs.size()) {
    return false;
  }
  for (size_t index = 0; index < left.glyphs.size(); ++index) {
    if (!GlyphFieldsEqual(left.glyphs[index], right.glyphs[index])) {
      return false;
    }
  }
  return true;
}

bool BuildShapeGeometryFromRecipe(const ModifierEvaluationContext* context,
                                  const vector::VectorModifierInput& input,
                                  std::unique_ptr<Geometry>* outGeometry) {
  if (context == nullptr || context->sources == nullptr || context->recipes == nullptr ||
      outGeometry == nullptr) {
    return false;
  }
  if (!IsFiniteMatrix(input.matrix)) {
    return false;
  }
  const auto sourceIt = context->sources->find(input.geometryId);
  if (sourceIt == context->sources->end() || sourceIt->second == nullptr ||
      sourceIt->second->parameterFailed) {
    return false;
  }
  std::vector<vector::TrimStep> emptyTrims = {};
  const std::vector<vector::TrimStep>& trims = input.trims != nullptr ? *input.trims : emptyTrims;
  auto geometry = std::make_unique<Geometry>();
  geometry->matrix = ToTGFXMatrix(input.matrix);
  const bool dropped = HasDropStep(trims);
  if (!dropped) {
    auto recipe =
        context->recipes->FindOrCreate(input.geometryId, trims, dropped, sourceIt->second);
    if (recipe == nullptr) {
      return false;
    }
    auto provider = std::make_shared<VectorSharedPathProvider>(recipe);
    auto shape = std::make_shared<ProviderShape>(std::move(provider), recipe->simplePath);
    if (shape == nullptr) {
      return false;
    }
    geometry->shape = std::move(shape);
  }
  *outGeometry = std::move(geometry);
  return true;
}

bool BuildTemplateGeometry(const ModifierEvaluationContext* context,
                           const vector::VectorModifierInput& input,
                           std::unique_ptr<Geometry>* outGeometry) {
  if (context == nullptr || context->sources == nullptr || outGeometry == nullptr) {
    return false;
  }
  if (!IsFiniteMatrix(input.matrix)) {
    return false;
  }
  const auto sourceIt = context->sources->find(input.geometryId);
  if (sourceIt == context->sources->end() || sourceIt->second == nullptr ||
      sourceIt->second->parameterFailed || sourceIt->second->geometry == nullptr) {
    return false;
  }
  auto geometry = sourceIt->second->geometry->clone();
  if (geometry == nullptr) {
    return false;
  }
  geometry->matrix = ToTGFXMatrix(input.matrix);
  geometry->hasTrim = false;
  geometry->trimDropped = false;
  *outGeometry = std::move(geometry);
  return true;
}

bool RegisterDerivedSource(ModifierEvaluationContext* context, const Geometry& geometry,
                           vector::GeometryRole role, vector::GeometryId* outGeometryId) {
  if (context == nullptr || context->sources == nullptr || context->nextGeometryId == nullptr ||
      outGeometryId == nullptr) {
    return false;
  }
  auto templateGeometry = geometry.clone();
  if (templateGeometry == nullptr) {
    return false;
  }
  templateGeometry->matrix = Matrix::I();
  templateGeometry->hasTrim = false;
  templateGeometry->trimDropped = false;
  auto source = CreateGeometryHostSource(std::move(templateGeometry), role, 0);
  if (source == nullptr) {
    return false;
  }
  uint64_t geometryId = 0;
  if (!AllocateId(context->nextGeometryId, &geometryId)) {
    return false;
  }
  if (!context->sources->emplace(geometryId, std::move(source)).second) {
    return false;
  }
  *outGeometryId = geometryId;
  return true;
}

class SharedVectorModifierHost final : public vector::VectorModifierHost {
 public:
  enum class Operation : uint8_t { RoundCorner, TextPath, TextModifier, ConvertTextToShape };

  SharedVectorModifierHost(Operation operation, VectorElement* element,
                           ModifierEvaluationContext* context)
      : operation(operation), element(element), context(context) {
  }

  bool evaluate(const std::vector<vector::VectorModifierInput>& inputs,
                std::vector<vector::VectorModifierResult>* outputs) const override {
    if (operation == Operation::ConvertTextToShape) {
      return EvaluateTextShapeConversion(inputs, outputs);
    }
    if (outputs == nullptr || element == nullptr || context == nullptr ||
        context->sources == nullptr || context->recipes == nullptr ||
        context->nextGeometryId == nullptr || inputs.size() > outputs->max_size()) {
      return false;
    }
    outputs->assign(inputs.size(), vector::VectorModifierResult{});
    VectorContext tempContext = {};
    if (inputs.size() > tempContext.geometries.max_size()) {
      return false;
    }
    tempContext.geometries.reserve(inputs.size());
    std::vector<std::unique_ptr<Geometry>> snapshots = {};
    snapshots.reserve(inputs.size());
    for (const auto& input : inputs) {
      std::unique_ptr<Geometry> geometry = nullptr;
      const bool hasTrims = input.trims != nullptr && !input.trims->empty();
      if (operation == Operation::RoundCorner || hasTrims) {
        if (!BuildShapeGeometryFromRecipe(context, input, &geometry)) {
          return false;
        }
      } else {
        if (!BuildTemplateGeometry(context, input, &geometry)) {
          return false;
        }
      }
      auto snapshot = geometry->clone();
      if (snapshot == nullptr) {
        return false;
      }
      snapshots.push_back(std::move(snapshot));
      tempContext.geometries.push_back(std::move(geometry));
    }
    VectorSharedElementHost::Apply(element, &tempContext);
    if (tempContext.geometries.size() != inputs.size()) {
      return false;
    }
    for (size_t index = 0; index < inputs.size(); ++index) {
      const auto* resultGeometry = tempContext.geometries[index].get();
      const auto* snapshot = snapshots[index].get();
      if (resultGeometry == nullptr || snapshot == nullptr) {
        return false;
      }
      bool unchanged = GeometryContentEqual(*snapshot, *resultGeometry);
      if (!unchanged && operation != Operation::RoundCorner && !resultGeometry->hasText()) {
        unchanged = true;
      }
      if (unchanged) {
        continue;
      }
      vector::GeometryRole role = vector::GeometryRole::Shape;
      if (operation != Operation::RoundCorner && resultGeometry->hasText()) {
        role = vector::GeometryRole::Text;
      }
      vector::GeometryId derivedId = 0;
      if (!RegisterDerivedSource(context, *resultGeometry, role, &derivedId)) {
        return false;
      }
      (*outputs)[index].outcome = vector::VectorModifierOutcome::Replaced;
      (*outputs)[index].geometryId = derivedId;
      (*outputs)[index].role = role;
    }
    return true;
  }

 private:
  bool EvaluateTextShapeConversion(const std::vector<vector::VectorModifierInput>& inputs,
                                   std::vector<vector::VectorModifierResult>* outputs) const {
    if (outputs == nullptr || context == nullptr || context->sources == nullptr ||
        context->recipes == nullptr || context->nextGeometryId == nullptr ||
        inputs.size() > outputs->max_size()) {
      return false;
    }
    outputs->assign(inputs.size(), vector::VectorModifierResult{});
    std::vector<vector::TrimStep> emptyTrims = {};
    for (size_t index = 0; index < inputs.size(); ++index) {
      const auto& input = inputs[index];
      if (input.trims != nullptr && !input.trims->empty()) {
        continue;
      }
      const auto sourceIt = context->sources->find(input.geometryId);
      if (sourceIt == context->sources->end() || sourceIt->second == nullptr ||
          sourceIt->second->parameterFailed || sourceIt->second->geometry == nullptr) {
        return false;
      }
      const auto& source = sourceIt->second;
      if (source->role != vector::GeometryRole::Text || !source->geometry->hasText()) {
        continue;
      }
      auto recipe = context->recipes->FindOrCreate(input.geometryId, emptyTrims, false, source);
      if (recipe == nullptr) {
        return false;
      }
      auto provider = std::make_shared<VectorSharedPathProvider>(recipe);
      auto shape = std::make_shared<ProviderShape>(std::move(provider), recipe->simplePath);
      if (shape == nullptr) {
        return false;
      }
      auto converted = std::make_unique<Geometry>();
      converted->shape = std::move(shape);
      vector::GeometryId derivedId = 0;
      if (!RegisterDerivedSource(context, *converted, vector::GeometryRole::Shape, &derivedId)) {
        return false;
      }
      (*outputs)[index].outcome = vector::VectorModifierOutcome::Replaced;
      (*outputs)[index].geometryId = derivedId;
      (*outputs)[index].role = vector::GeometryRole::Shape;
    }
    return true;
  }

  Operation operation = Operation::RoundCorner;
  VectorElement* element = nullptr;
  ModifierEvaluationContext* context = nullptr;
};

class SharedVectorMergeHost final : public vector::VectorMergeHost {
 public:
  SharedVectorMergeHost(VectorElement* element, ModifierEvaluationContext* context)
      : element(element), context(context) {
  }

  bool evaluate(const std::vector<vector::VectorModifierInput>& inputs,
                vector::VectorMergeResult* result) const override {
    if (result == nullptr || element == nullptr || context == nullptr ||
        context->sources == nullptr || context->recipes == nullptr ||
        context->nextGeometryId == nullptr) {
      return false;
    }
    *result = {};
    result->outcome = vector::VectorMergeOutcome::NoGeometry;
    if (inputs.empty()) {
      return true;
    }
    VectorContext tempContext = {};
    if (inputs.size() > tempContext.geometries.max_size()) {
      return false;
    }
    tempContext.geometries.reserve(inputs.size());
    for (const auto& input : inputs) {
      std::unique_ptr<Geometry> geometry = nullptr;
      if (!BuildShapeGeometryFromRecipe(context, input, &geometry)) {
        return false;
      }
      tempContext.geometries.push_back(std::move(geometry));
    }
    VectorSharedElementHost::Apply(element, &tempContext);
    if (tempContext.geometries.empty()) {
      result->outcome = vector::VectorMergeOutcome::ReplaceEmpty;
      return true;
    }
    if (tempContext.geometries.size() != 1 || tempContext.geometries[0] == nullptr) {
      return false;
    }
    const auto* mergedGeometry = tempContext.geometries[0].get();
    if (mergedGeometry->shape == nullptr) {
      result->outcome = vector::VectorMergeOutcome::ReplaceEmpty;
      return true;
    }
    vector::GeometryId derivedId = 0;
    if (!RegisterDerivedSource(context, *mergedGeometry, vector::GeometryRole::Shape, &derivedId)) {
      return false;
    }
    result->outcome = vector::VectorMergeOutcome::Replace;
    result->geometryId = derivedId;
    result->role = vector::GeometryRole::Shape;
    return true;
  }

 private:
  VectorElement* element = nullptr;
  ModifierEvaluationContext* context = nullptr;
};

bool ExecuteLayout(const std::vector<LayoutOp>& ops, const vector::GeometryEvaluator* evaluator,
                   ModifierEvaluationContext* modifierContext,
                   vector::VectorLayoutResult* outResult) {
  if (evaluator == nullptr || modifierContext == nullptr || outResult == nullptr) {
    return false;
  }
  vector::VectorLayout layout;
  for (const auto& op : ops) {
    vector::VectorStatus status = vector::VectorStatus::Ok;
    switch (op.kind) {
      case LayoutOpKind::AddGeometry:
        status = layout.addGeometry(op.geometryId, op.matrix, op.pointCount, op.role);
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
      case LayoutOpKind::RoundCorner: {
        if (op.element == nullptr) {
          return false;
        }
        SharedVectorModifierHost host(SharedVectorModifierHost::Operation::RoundCorner, op.element,
                                      modifierContext);
        status = layout.applyModifier(op.modifierId, vector::VectorModifierSelection::LiveGeometry,
                                      &host);
        break;
      }
      case LayoutOpKind::MergePath: {
        if (op.element == nullptr) {
          return false;
        }
        SharedVectorMergeHost host(op.element, modifierContext);
        status = layout.mergePath(op.modifierId, &host);
        break;
      }
      case LayoutOpKind::TextPath: {
        if (op.element == nullptr) {
          return false;
        }
        SharedVectorModifierHost host(SharedVectorModifierHost::Operation::TextPath, op.element,
                                      modifierContext);
        status =
            layout.applyModifier(op.modifierId, vector::VectorModifierSelection::TextOnly, &host);
        break;
      }
      case LayoutOpKind::TextModifier: {
        if (op.element == nullptr) {
          return false;
        }
        SharedVectorModifierHost host(SharedVectorModifierHost::Operation::TextModifier, op.element,
                                      modifierContext);
        status =
            layout.applyModifier(op.modifierId, vector::VectorModifierSelection::TextOnly, &host);
        break;
      }
      case LayoutOpKind::ConvertTextToShape: {
        SharedVectorModifierHost host(SharedVectorModifierHost::Operation::ConvertTextToShape,
                                      nullptr, modifierContext);
        status =
            layout.applyModifier(op.modifierId, vector::VectorModifierSelection::TextOnly, &host);
        break;
      }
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

std::unique_ptr<Painter> CreateSharedPainter(float opacity, const FillStyle* fillStyle,
                                             const StrokeStyle* strokeStyle,
                                             const std::shared_ptr<Shader>& shader,
                                             const std::shared_ptr<ColorSource>& colorSource) {
  if (fillStyle != nullptr) {
    return MakeFillPainter(shader, colorSource, ToPathFillType(fillStyle->fillRule()),
                           fillStyle->blendMode(), opacity, fillStyle->placement());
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
                           std::move(pathEffect), strokeStyle->blendMode(), opacity,
                           strokeStyle->placement());
}

bool SlotMatches(const VectorSharedCache::Slot& slot, uint64_t instanceId,
                 vector::GeometryId geometryId, const std::vector<vector::TrimStep>& trims,
                 const std::vector<vector::RepeaterCopyStep>& copies, bool textSlot) {
  if (slot.instanceId != instanceId || slot.geometryId != geometryId || slot.textSlot != textSlot ||
      !TrimStepsEqual(slot.trims, trims) || !RepeaterCopyStepsEqual(slot.copies, copies) ||
      slot.recipe == nullptr) {
    return false;
  }
  if (textSlot) {
    return slot.shape == nullptr;
  }
  return slot.shape != nullptr;
}

bool IsTextGeometrySlot(const vector::VectorGeometryEntry& entry, const HostSource& source) {
  return entry.role == vector::GeometryRole::Text && source.role == vector::GeometryRole::Text &&
         entry.trims.empty() && !entry.dropped && source.geometry != nullptr &&
         source.geometry->hasText();
}

struct LayoutSlotCounts final {
  size_t geometries = 0;
  size_t styles = 0;
};

struct UnpaintedGeometry {
  std::shared_ptr<Shape> shape = nullptr;
  Matrix matrix = Matrix::I();
};

void RecordUnpaintedGeometry(UnpaintedGeometry geometry, LayerRecorder* recorder) {
  recorder->setMatrix(geometry.matrix);
  recorder->addShape(std::move(geometry.shape), nullptr);
  recorder->resetMatrix();
}

void RecordPaintersAndFindUnpainted(const VectorContext& context, LayerRecorder* recorder,
                                    std::vector<UnpaintedGeometry>* deferred) {
  std::unordered_set<const Geometry*> captured = {};
  captured.reserve(context.geometries.size());
  for (const auto& painter : context.painters) {
    DEBUG_ASSERT(painter != nullptr);
    painter->draw(recorder);
    captured.insert(painter->geometries.begin(), painter->geometries.end());
  }
  for (const auto& geometry : context.geometries) {
    DEBUG_ASSERT(geometry != nullptr);
    if (captured.count(geometry.get()) != 0) {
      continue;
    }
    auto shape = geometry->getShape();
    if (shape == nullptr) {
      continue;
    }
    // getShape() can extract a text transform into geometry->matrix.
    UnpaintedGeometry unpainted = {std::move(shape), geometry->matrix};
    if (deferred == nullptr) {
      RecordUnpaintedGeometry(std::move(unpainted), recorder);
    } else {
      deferred->push_back(std::move(unpainted));
    }
  }
}

class LayoutSlotCountHost final {
 public:
  bool visitCopy(const vector::VectorVisitCopy& /*copy*/,
                 const std::vector<vector::VectorGeometryEntry>& geometries,
                 const std::vector<vector::VectorStyleEntry>& styles) {
    if (counts == nullptr) {
      return false;
    }
    if (geometries.size() > std::numeric_limits<size_t>::max() - counts->geometries) {
      return false;
    }
    counts->geometries += geometries.size();
    if (styles.size() > std::numeric_limits<size_t>::max() - counts->styles) {
      return false;
    }
    counts->styles += styles.size();
    return true;
  }

  LayoutSlotCounts* counts = nullptr;
};

class LayoutCopyConsumer final {
 public:
  LayoutCopyConsumer() = default;

  bool visitCopy(const vector::VectorVisitCopy& copy,
                 const std::vector<vector::VectorGeometryEntry>& baseGeometries,
                 const std::vector<vector::VectorStyleEntry>& baseStyles) {
    if (context == nullptr || sources == nullptr || styleSources == nullptr || recipes == nullptr ||
        baseInstanceIndices == nullptr || nextSlots == nullptr || !std::isfinite(copy.copyAlpha) ||
        (copy.hasRepeat && !IsFiniteMatrix(copy.copyMatrix))) {
      return false;
    }
    const size_t copyGeometryStart = context->geometries.size();
    if (baseGeometries.size() > context->geometries.max_size() - copyGeometryStart ||
        baseGeometries.size() > nextSlots->max_size() ||
        nextSlots->size() > nextSlots->max_size() - baseGeometries.size()) {
      return false;
    }
    for (size_t index = 0; index < baseGeometries.size(); ++index) {
      const auto& entry = baseGeometries[index];
      vector::Matrix finalMatrix = entry.matrix;
      std::vector<vector::RepeaterCopyStep> copies = entry.copies;
      uint64_t instanceId = entry.instanceId;
      if (copy.hasRepeat) {
        finalMatrix = copy.mapMatrix(entry.matrix);
        if (!IsFiniteMatrix(finalMatrix) || copies.size() >= copies.max_size()) {
          return false;
        }
        copies.reserve(copies.size() + 1);
        copies.insert(copies.begin(), vector::RepeaterCopyStep{copy.repeaterId, copy.copyIndex});
        if (nextExpandedInstanceId == std::numeric_limits<uint64_t>::max()) {
          return false;
        }
        instanceId = nextExpandedInstanceId;
        nextExpandedInstanceId += 1;
      } else if (!IsFiniteMatrix(finalMatrix)) {
        return false;
      }
      const auto sourceIt = sources->find(entry.geometryId);
      if (sourceIt == sources->end() || sourceIt->second == nullptr ||
          sourceIt->second->parameterFailed) {
        return false;
      }
      const auto& source = sourceIt->second;
      const bool textSlot = IsTextGeometrySlot(entry, *source);
      auto recipe = recipes->FindOrCreate(entry.geometryId, entry.trims, entry.dropped, source);
      if (recipe == nullptr) {
        return false;
      }
      const VectorSharedCache::Slot* cachedSlot = nullptr;
      if (canReusePrevious && previous != nullptr && slotIndex < previous->slots.size()) {
        const auto& candidate = previous->slots[slotIndex];
        if (candidate.recipe == recipe &&
            SlotMatches(candidate, instanceId, entry.geometryId, entry.trims, copies, textSlot)) {
          cachedSlot = &candidate;
        }
      }
      slotIndex += 1;
      std::shared_ptr<Shape> shape = nullptr;
      std::shared_ptr<const VectorSharedRecipe> slotRecipe = nullptr;
      if (cachedSlot != nullptr) {
        shape = cachedSlot->shape;
        slotRecipe = cachedSlot->recipe;
      } else {
        shapeCacheMisses += 1;
        slotRecipe = recipe;
        if (!textSlot) {
          auto provider = std::make_shared<VectorSharedPathProvider>(slotRecipe);
          shape = std::make_shared<ProviderShape>(std::move(provider), slotRecipe->simplePath);
          if (shape == nullptr) {
            return false;
          }
        }
      }
      std::unique_ptr<Geometry> geometry = nullptr;
      if (textSlot) {
        geometry = source->geometry->clone();
        if (geometry == nullptr) {
          return false;
        }
        geometry->matrix = ToTGFXMatrix(finalMatrix);
        geometry->hasTrim = false;
        geometry->trimDropped = entry.dropped;
      } else {
        if (shape == nullptr) {
          return false;
        }
        geometry = std::make_unique<Geometry>();
        geometry->shape = shape;
        geometry->matrix = ToTGFXMatrix(finalMatrix);
        geometry->hasTrim = !entry.trims.empty();
        geometry->trimDropped = entry.dropped;
      }
      context->geometries.push_back(std::move(geometry));
      VectorSharedCache::Slot slot = {};
      slot.instanceId = instanceId;
      slot.geometryId = entry.geometryId;
      slot.trims = entry.trims;
      slot.copies = std::move(copies);
      slot.recipe = std::move(slotRecipe);
      slot.shape = std::move(shape);
      slot.textSlot = textSlot;
      nextSlots->push_back(std::move(slot));
    }
    if (!AppendCopyPainters(copy, baseStyles, copyGeometryStart, baseGeometries.size())) {
      return false;
    }
    if (staging != nullptr) {
      peakRecordingGeometries = std::max(peakRecordingGeometries, context->geometries.size());
      peakRecordingPainters = std::max(peakRecordingPainters, context->painters.size());
      RecordPaintersAndFindUnpainted(*context, staging, &deferred);
      context->painters.clear();
      context->geometries.clear();
    }
    return true;
  }

  void recordDeferred() {
    // Unpainted geometry goes after all painters, including those in later copies.
    for (auto& geometry : deferred) {
      RecordUnpaintedGeometry(std::move(geometry), staging);
    }
    deferred.clear();
  }

  const SharedSourceMap* sources = nullptr;
  const StyleSourceMap* styleSources = nullptr;
  RecipeStore* recipes = nullptr;
  const std::unordered_map<uint64_t, size_t>* baseInstanceIndices = nullptr;
  const VectorSharedCache* previous = nullptr;
  bool canReusePrevious = false;
  VectorContext* context = nullptr;
  std::vector<VectorSharedCache::Slot>* nextSlots = nullptr;
  uint64_t nextExpandedInstanceId = 1;
  size_t slotIndex = 0;
  size_t shapeCacheMisses = 0;
  LayerRecorder* staging = nullptr;
  size_t peakRecordingGeometries = 0;
  size_t peakRecordingPainters = 0;

 private:
  bool AppendCopyPainters(const vector::VectorVisitCopy& copy,
                          const std::vector<vector::VectorStyleEntry>& baseStyles,
                          size_t copyGeometryStart, size_t copyGeometryCount) {
    if (baseStyles.size() > context->painters.max_size() - context->painters.size()) {
      return false;
    }
    for (const auto& style : baseStyles) {
      const auto sourceIt = styleSources->find(style.styleId);
      if (sourceIt == styleSources->end()) {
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
      const float opacity = copy.mapOpacity(style.opacity);
      if (!std::isfinite(opacity)) {
        return false;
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
      auto painter = CreateSharedPainter(opacity, fillStyle, strokeStyle, resolved.shader,
                                         resolved.colorSource);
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
        const auto found = baseInstanceIndices->find(binding.instanceId);
        if (found == baseInstanceIndices->end() || found->second >= copyGeometryCount) {
          return false;
        }
        const size_t contextIndex = copyGeometryStart + found->second;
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

  std::unordered_map<vector::StyleId, ResolvedStyleSource> resolvedSources = {};
  std::vector<UnpaintedGeometry> deferred = {};
};

bool BuildBaseInstanceIndices(const vector::VectorLayoutResult& result,
                              std::unordered_map<uint64_t, size_t>* outIndices) {
  if (outIndices == nullptr) {
    return false;
  }
  outIndices->clear();
  outIndices->reserve(result.geometries.size());
  for (size_t index = 0; index < result.geometries.size(); ++index) {
    const auto& entry = result.geometries[index];
    if (entry.instanceId == 0 || !IsFiniteMatrix(entry.matrix)) {
      return false;
    }
    if (!outIndices->emplace(entry.instanceId, index).second) {
      return false;
    }
  }
  for (const auto& style : result.styles) {
    if (!std::isfinite(style.opacity)) {
      return false;
    }
    for (const auto& binding : style.bindings) {
      if (!IsFiniteMatrix(binding.bindingMatrix)) {
        return false;
      }
      if (outIndices->find(binding.instanceId) == outIndices->end()) {
        return false;
      }
    }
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
  if (source == nullptr || source->parameterFailed || source->geometry == nullptr) {
    pathFailed = true;
    return;
  }
  auto geometry = source->geometry->clone();
  if (geometry == nullptr) {
    pathFailed = true;
    return;
  }
  auto shape = geometry->getShape();
  if (shape == nullptr) {
    pathFailed = true;
    return;
  }
  Path path = shape->getPath();
  if (!IsFiniteVectorPath(path)) {
    pathFailed = true;
    return;
  }
  bool failed = false;
  path = ApplyTrims(std::move(path), &failed);
  if (failed) {
    pathFailed = true;
    return;
  }
  cachedPath = std::move(path);
}

Path VectorSharedRecipe::GetPath() const {
  std::call_once(materializeOnce, &VectorSharedRecipe::ComputePath, this);
  return pathFailed ? Path{} : cachedPath;
}

Path VectorSharedRecipe::GetPath(float resolutionScale) const {
  if (!std::isfinite(resolutionScale) || resolutionScale <= 0.0f ||
      FloatNearlyEqual(resolutionScale, 1.0f)) {
    return GetPath();
  }
  // Scaled outlines are rebuilt from the source geometry and leave the cached scale-1 path and
  // counters untouched.
  if (source == nullptr || source->parameterFailed || source->geometry == nullptr) {
    return {};
  }
  auto geometry = source->geometry->clone();
  if (geometry == nullptr) {
    return {};
  }
  auto shape = geometry->getShape();
  if (shape == nullptr) {
    return {};
  }
  Path path = shape->isSimplePath() ? shape->getPath()
                                    : ShapeUtils::GetShapeRenderingPath(shape, resolutionScale);
  if (!IsFiniteVectorPath(path)) {
    return {};
  }
  bool failed = false;
  path = ApplyTrims(std::move(path), &failed);
  return failed ? Path{} : path;
}

Path VectorSharedRecipe::ApplyTrims(Path path, bool* failed) const {
  if (failed == nullptr) {
    return {};
  }
  *failed = false;
  for (const auto& step : trims) {
    if (step.action == evaluation::TrimSlotAction::Keep) {
      continue;
    }
    if (step.action == evaluation::TrimSlotAction::Drop) {
      path = {};
      break;
    }
    if (step.action != evaluation::TrimSlotAction::Apply) {
      *failed = true;
      break;
    }
    if (step.reverseInput) {
      path.reverse();
    }
    Path trimmed = {};
    const auto result = TrimVectorPathByLength(path, step.localStart, step.localEnd, &trimmed);
    if (result == evaluation::TrimPathResult::Invalid) {
      *failed = true;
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
    *failed = true;
    break;
  }
  return path;
}

PathFillType VectorSharedRecipe::GetFillType() const {
  if (source == nullptr || source->parameterFailed || source->geometry == nullptr) {
    return PathFillType::Winding;
  }
  const auto& shape = source->geometry->shape;
  if (shape != nullptr) {
    return shape->fillType();
  }
  if (source->geometry->hasText()) {
    return PathFillType::Winding;
  }
  return GetPath().getFillType();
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

static bool EvaluateVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                                 std::shared_ptr<VectorSharedCache>* cache, VectorContext* context,
                                 LayerRecorder* staging) {
  if (cache == nullptr || context == nullptr) {
    return FailEvaluation(context);
  }
  CollectState collected = {};
  std::vector<uint64_t> rootTransforms = {};
  if (!CollectScope(elements, &collected, 0, &rootTransforms)) {
    return FailEvaluation(context);
  }
  auto previousCache = *cache;
  const bool keyMatches = previousCache != nullptr && previousCache->key == collected.key &&
                          previousCache->keyPaths == collected.keyPaths;
  const auto* previous = previousCache.get();
  auto counters = previousCache != nullptr && previousCache->counters != nullptr
                      ? previousCache->counters
                      : std::make_shared<VectorSharedCounters>();
  RecipeStore recipes(counters);
  if (previous != nullptr) {
    recipes.Import(previous->recipes, keyMatches ? nullptr : &collected.sources);
  }
  HostGeometryEvaluator evaluator(&collected.sources, &recipes);
  ModifierEvaluationContext modifierContext = {};
  modifierContext.sources = &collected.sources;
  modifierContext.recipes = &recipes;
  modifierContext.nextGeometryId = &collected.nextGeometryId;
  vector::VectorLayoutResult layoutResult = {};
  if (!ExecuteLayout(collected.ops, &evaluator, &modifierContext, &layoutResult)) {
    return FailEvaluation(context);
  }
  std::unordered_map<uint64_t, size_t> baseInstanceIndices = {};
  if (!BuildBaseInstanceIndices(layoutResult, &baseInstanceIndices)) {
    return FailEvaluation(context);
  }
  LayoutSlotCounts counts = {};
  counts.geometries = layoutResult.geometries.size();
  counts.styles = layoutResult.styles.size();
  if (layoutResult.hasTrailingRepeat && staging == nullptr) {
    counts.geometries = 0;
    counts.styles = 0;
    LayoutSlotCountHost countHost = {};
    countHost.counts = &counts;
    if (!vector::VisitVectorLayoutResult(layoutResult, &countHost)) {
      return FailEvaluation(context);
    }
  }
  // Recording releases each copy before the next one; queries retain the whole context.
  const size_t workingGeometries = staging != nullptr ? layoutResult.geometries.size()
                                                       : counts.geometries;
  const size_t workingStyles = staging != nullptr ? layoutResult.styles.size() : counts.styles;
  const size_t baseGeometryCount = context->geometries.size();
  const size_t basePainterCount = context->painters.size();
  if (workingGeometries <= context->geometries.max_size() - baseGeometryCount) {
    context->geometries.reserve(baseGeometryCount + workingGeometries);
  }
  if (workingStyles <= context->painters.max_size() - basePainterCount) {
    context->painters.reserve(basePainterCount + workingStyles);
  }
  std::vector<VectorSharedCache::Slot> nextSlots = {};
  if (counts.geometries <= nextSlots.max_size()) {
    nextSlots.reserve(counts.geometries);
  }
  LayoutCopyConsumer consumer = {};
  consumer.sources = &collected.sources;
  consumer.styleSources = &collected.styleSources;
  consumer.recipes = &recipes;
  consumer.baseInstanceIndices = &baseInstanceIndices;
  consumer.previous = previous;
  consumer.canReusePrevious = previous != nullptr &&
                              (staging != nullptr || previous->slots.size() == counts.geometries);
  consumer.context = context;
  consumer.nextSlots = &nextSlots;
  consumer.staging = staging;
  consumer.shapeCacheMisses = previousCache != nullptr ? previousCache->shapeCacheMisses : 0;
  if (!vector::VisitVectorLayoutResult(layoutResult, &consumer)) {
    return FailEvaluation(context);
  }
  if (staging != nullptr) {
    consumer.recordDeferred();
  }
  auto nextCache = std::make_shared<VectorSharedCache>();
  nextCache->key = std::move(collected.key);
  nextCache->keyPaths = std::move(collected.keyPaths);
  nextCache->slots = std::move(nextSlots);
  nextCache->recipes = recipes.ReleaseRecipes();
  nextCache->counters = counters;
  nextCache->shapeCacheMisses = consumer.shapeCacheMisses;
  nextCache->peakRecordingGeometries = consumer.peakRecordingGeometries;
  nextCache->peakRecordingPainters = consumer.peakRecordingPainters;
  *cache = std::move(nextCache);
  return true;
}

bool TryEvaluateVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                             std::shared_ptr<VectorSharedCache>* cache, VectorContext* context) {
  return EvaluateVectorShared(elements, cache, context, nullptr);
}

bool TryRecordVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                           std::shared_ptr<VectorSharedCache>* cache, LayerRecorder* staging) {
  if (staging == nullptr) {
    return false;
  }
  VectorContext context = {};
  return EvaluateVectorShared(elements, cache, &context, staging);
}

void RecordVectorContext(VectorContext* context, LayerRecorder* recorder) {
  RecordPaintersAndFindUnpainted(*context, recorder, nullptr);
}

}  // namespace tgfx
