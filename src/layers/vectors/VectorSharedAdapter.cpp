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
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <utility>
#include "Painter.h"
#include "VectorContext.h"
#include "VectorGeometryUtils.h"
#include "core/PathRef.h"
#include "core/shapes/ProviderShape.h"
#include "layers/DashEffect.h"
#include "tgfx/core/PathGeometry.h"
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
#include "vector/PathAlgorithms.h"
#include "vector/VectorScope.h"

namespace tgfx {

namespace {

// The cache key records local geometry, modifiers and group boundaries only. Paint values,
// group/copy transforms and group/copy alpha stay out so paint-only and pose-only changes keep
// reusing the cached slot Geometry and Shape instances.
static constexpr uint64_t KEY_MARKER_POLYSTAR = 1;
static constexpr uint64_t KEY_MARKER_TRIM = 2;
static constexpr uint64_t KEY_MARKER_REPEATER = 3;
static constexpr uint64_t KEY_MARKER_GROUP = 4;
static constexpr uint64_t KEY_MARKER_GROUP_END = 5;
static constexpr uint64_t KEY_MARKER_RECTANGLE = 6;
static constexpr uint64_t KEY_MARKER_ELLIPSE = 7;
static constexpr uint64_t KEY_MARKER_SHAPEPATH = 8;

struct SharedVectorIds {
  uint64_t nextShape = 1;
  uint64_t nextPaint = 1;
  uint64_t nextTrim = 1;
  uint64_t nextRepeater = 1;
};

struct PaintSource {
  const FillStyle* fillStyle = nullptr;
  const StrokeStyle* strokeStyle = nullptr;
};

struct SharedSourceInfo {
  Path sourcePath = {};
  bool hasSourcePath = false;
  Rect bounds = Rect::MakeEmpty();
  bool simplePath = false;
};

struct SubmitState {
  vector::VectorContext* context = nullptr;
  std::vector<uint64_t>* key = nullptr;
  std::vector<Path>* keyPaths = nullptr;
  SharedVectorIds* ids = nullptr;
  std::unordered_map<uint64_t, PaintSource>* paintSources = nullptr;
  std::unordered_map<uint64_t, SharedSourceInfo>* sourceInfos = nullptr;
};

PathFillType ToPathFillType(evaluation::FillRule fillRule) {
  switch (fillRule) {
    case evaluation::FillRule::Winding:
      return PathFillType::Winding;
    case evaluation::FillRule::EvenOdd:
      return PathFillType::EvenOdd;
    case evaluation::FillRule::InverseWinding:
      return PathFillType::InverseWinding;
    case evaluation::FillRule::InverseEvenOdd:
      return PathFillType::InverseEvenOdd;
  }
  return PathFillType::Winding;
}

evaluation::FillRule ToEvaluationFillRule(FillRule fillRule) {
  switch (fillRule) {
    case FillRule::Winding:
      return evaluation::FillRule::Winding;
    case FillRule::EvenOdd:
      return evaluation::FillRule::EvenOdd;
  }
  return evaluation::FillRule::Winding;
}

evaluation::StrokeAlignMode ToEvaluationStrokeAlign(StrokeAlign align) {
  switch (align) {
    case StrokeAlign::Center:
      return evaluation::StrokeAlignMode::Center;
    case StrokeAlign::Inside:
      return evaluation::StrokeAlignMode::Inside;
    case StrokeAlign::Outside:
      return evaluation::StrokeAlignMode::Outside;
  }
  return evaluation::StrokeAlignMode::Center;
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

bool IsSupportedSharedScope(const std::vector<std::shared_ptr<VectorElement>>& elements,
                            size_t depth) {
  for (const auto& element : elements) {
    if (element == nullptr || !element->enabled()) {
      continue;
    }
    switch (element->type()) {
      case VectorElement::Type::Rectangle:
      case VectorElement::Type::Ellipse:
      case VectorElement::Type::ShapePath:
      case VectorElement::Type::Polystar:
      case VectorElement::Type::FillStyle:
      case VectorElement::Type::StrokeStyle:
      case VectorElement::Type::TrimPath:
      case VectorElement::Type::Repeater:
        break;
      case VectorElement::Type::VectorGroup: {
        if (depth >= evaluation::MaxVectorScopeDepth) {
          return false;
        }
        const auto* group = static_cast<const VectorGroup*>(element.get());
        if (!IsSupportedSharedScope(group->elements(), depth + 1)) {
          return false;
        }
        break;
      }
      case VectorElement::Type::RoundCorner:
      case VectorElement::Type::MergePath:
      case VectorElement::Type::Text:
      case VectorElement::Type::TextPath:
      case VectorElement::Type::TextModifier:
        return false;
      default:
        return false;
    }
  }
  return true;
}

bool AddPathSlot(vector::VectorContext* context, const Path& path, const vector::Matrix& matrix,
                 uint64_t sourceId) {
  evaluation::PathGeometry geometry = {};
  if (!MakeVectorGeometryFromPath(path, &geometry)) {
    return false;
  }
  return context->addGeometry(std::move(geometry), matrix, sourceId) == vector::VectorStatus::Ok;
}

bool SubmitScope(const std::vector<std::shared_ptr<VectorElement>>& elements, SubmitState* state,
                 size_t depth) {
  const vector::Matrix identity = {};
  for (const auto& element : elements) {
    if (element == nullptr || !element->enabled()) {
      continue;
    }
    switch (element->type()) {
      case VectorElement::Type::Rectangle: {
        const auto* rectangle = static_cast<const Rectangle*>(element.get());
        Path path = {};
        if (!detail::BuildRectangleGeometryPath(rectangle->position(), rectangle->size(),
                                                rectangle->roundness(), rectangle->smoothness(),
                                                rectangle->reversed(), &path)) {
          break;
        }
        if (path.isEmpty() && !path.isInverseFillType()) {
          break;
        }
        AppendRectangleKey(rectangle, state->key);
        const auto id = state->ids->nextShape++;
        SharedSourceInfo sourceInfo = {};
        sourceInfo.sourcePath = path;
        sourceInfo.hasSourcePath = true;
        sourceInfo.bounds = path.getBounds();
        sourceInfo.simplePath = true;
        if (!AddPathSlot(state->context, path, identity, id)) {
          return false;
        }
        state->sourceInfos->emplace(id, std::move(sourceInfo));
        break;
      }
      case VectorElement::Type::Ellipse: {
        const auto* ellipse = static_cast<const Ellipse*>(element.get());
        Path path = {};
        if (!detail::BuildEllipseGeometryPath(ellipse->position(), ellipse->size(),
                                              ellipse->reversed(), &path)) {
          break;
        }
        if (path.isEmpty() && !path.isInverseFillType()) {
          break;
        }
        AppendEllipseKey(ellipse, state->key);
        const auto id = state->ids->nextShape++;
        SharedSourceInfo sourceInfo = {};
        sourceInfo.sourcePath = path;
        sourceInfo.hasSourcePath = true;
        sourceInfo.bounds = path.getBounds();
        sourceInfo.simplePath = true;
        if (!AddPathSlot(state->context, path, identity, id)) {
          return false;
        }
        state->sourceInfos->emplace(id, std::move(sourceInfo));
        break;
      }
      case VectorElement::Type::ShapePath: {
        const auto* shapePath = static_cast<const ShapePath*>(element.get());
        const auto& path = shapePath->path();
        if (path.isEmpty() && !path.isInverseFillType()) {
          break;
        }
        evaluation::PathGeometry geometry = {};
        if (!MakeVectorGeometryFromPath(path, &geometry)) {
          return false;
        }
        if (shapePath->reversed()) {
          evaluation::PathGeometry reversedGeometry = {};
          if (!evaluation::ReversePathGeometry(geometry, &reversedGeometry)) {
            return false;
          }
          geometry = std::move(reversedGeometry);
        }
        AppendShapePathKey(shapePath, state->key, state->keyPaths);
        const auto position = shapePath->position();
        const auto matrix = ToVectorMatrix(Matrix::MakeTrans(position.x, position.y));
        const auto id = state->ids->nextShape++;
        if (state->context->addGeometry(std::move(geometry), matrix, id) !=
            vector::VectorStatus::Ok) {
          return false;
        }
        Path sourcePath = path;
        if (shapePath->reversed()) {
          sourcePath.reverse();
        }
        SharedSourceInfo sourceInfo = {};
        sourceInfo.sourcePath = std::move(sourcePath);
        sourceInfo.hasSourcePath = true;
        sourceInfo.bounds = path.getBounds();
        sourceInfo.simplePath = !shapePath->reversed();
        state->sourceInfos->emplace(id, std::move(sourceInfo));
        break;
      }
      case VectorElement::Type::Polystar: {
        const auto* polystar = static_cast<const Polystar*>(element.get());
        AppendPolystarKey(polystar, state->key);
        const auto id = state->ids->nextShape++;
        if (state->context->addPolystar(ToPolystarGeometry(polystar), identity, id) !=
            vector::VectorStatus::Ok) {
          return false;
        }
        const auto pos = polystar->position();
        const float radius = polystar->outerRadius();
        SharedSourceInfo sourceInfo = {};
        sourceInfo.bounds =
            Rect::MakeXYWH(pos.x - radius, pos.y - radius, radius * 2.0f, radius * 2.0f);
        state->sourceInfos->emplace(id, std::move(sourceInfo));
        break;
      }
      case VectorElement::Type::FillStyle: {
        const auto* fillStyle = static_cast<const FillStyle*>(element.get());
        if (fillStyle->colorSource() == nullptr) {
          break;
        }
        const auto id = state->ids->nextPaint++;
        PaintSource source = {};
        source.fillStyle = fillStyle;
        state->paintSources->emplace(id, source);
        vector::PaintToken token = {};
        token.sourceId = id;
        token.kind = vector::PaintKind::Fill;
        token.alpha = fillStyle->alpha();
        token.fillRule = ToEvaluationFillRule(fillStyle->fillRule());
        if (state->context->addFill(token) != vector::VectorStatus::Ok) {
          return false;
        }
        break;
      }
      case VectorElement::Type::StrokeStyle: {
        const auto* strokeStyle = static_cast<const StrokeStyle*>(element.get());
        if (strokeStyle->colorSource() == nullptr || strokeStyle->strokeWidth() <= 0.0f) {
          break;
        }
        const auto id = state->ids->nextPaint++;
        PaintSource source = {};
        source.strokeStyle = strokeStyle;
        state->paintSources->emplace(id, source);
        vector::PaintToken token = {};
        token.sourceId = id;
        token.kind = vector::PaintKind::Stroke;
        token.alpha = strokeStyle->alpha();
        token.strokeWidth = strokeStyle->strokeWidth();
        token.strokeAlign = ToEvaluationStrokeAlign(strokeStyle->strokeAlign());
        if (state->context->addFill(token) != vector::VectorStatus::Ok) {
          return false;
        }
        break;
      }
      case VectorElement::Type::TrimPath: {
        const auto* trimPath = static_cast<const TrimPath*>(element.get());
        AppendTrimKey(trimPath, state->key);
        const auto id = state->ids->nextTrim++;
        const auto kind = trimPath->trimType() == TrimPathType::Continuous
                              ? vector::TrimKind::Continuous
                              : vector::TrimKind::Separate;
        if (state->context->trimPath(trimPath->start(), trimPath->end(), trimPath->offset(), kind,
                                     id) != vector::VectorStatus::Ok) {
          return false;
        }
        break;
      }
      case VectorElement::Type::Repeater: {
        const auto* repeater = static_cast<const Repeater*>(element.get());
        AppendRepeaterKey(repeater, state->key);
        const auto id = state->ids->nextRepeater++;
        const auto order = repeater->order() == RepeaterOrder::BelowOriginal
                               ? evaluation::RepeaterOrder::BelowOriginal
                               : evaluation::RepeaterOrder::AboveOriginal;
        if (state->context->repeat(ToRepeaterCopyValues(repeater), order, id) !=
            vector::VectorStatus::Ok) {
          return false;
        }
        break;
      }
      case VectorElement::Type::VectorGroup: {
        if (depth >= evaluation::MaxVectorScopeDepth) {
          return false;
        }
        auto* group = static_cast<VectorGroup*>(element.get());
        const auto groupMatrix = ToVectorMatrix(group->getMatrix());
        AppendWord(state->key, KEY_MARKER_GROUP);
        if (state->context->beginGroup(groupMatrix, group->alpha()) != vector::VectorStatus::Ok) {
          return false;
        }
        if (!SubmitScope(group->elements(), state, depth + 1)) {
          return false;
        }
        if (state->context->endGroup() != vector::VectorStatus::Ok) {
          return false;
        }
        AppendWord(state->key, KEY_MARKER_GROUP_END);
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

void ClearVectorContext(VectorContext* context) {
  context->geometries.clear();
  context->painters.clear();
}

bool IsCachedSlotMatch(const VectorSharedCache::Slot& slot, uint64_t slotId, uint64_t sourceId,
                       const std::vector<uint64_t>& trimIds) {
  return slot.slotId == slotId && slot.sourceId == sourceId && slot.trimIds == trimIds &&
         slot.geometry != nullptr && slot.shape != nullptr;
}

std::shared_ptr<Shape> CreateSharedShape(const std::shared_ptr<const vector::Geometry>& geometry,
                                         const SharedSourceInfo* sourceInfo, bool hasTemplate,
                                         bool simplePath) {
  if (geometry == nullptr || geometry->failed()) {
    return nullptr;
  }
  std::shared_ptr<PathProvider> provider = nullptr;
  if (sourceInfo == nullptr) {
    provider = std::make_shared<VectorPathProvider>(geometry);
  } else if (hasTemplate) {
    provider =
        std::make_shared<VectorPathProvider>(geometry, sourceInfo->sourcePath, sourceInfo->bounds);
  } else {
    provider = std::make_shared<VectorPathProvider>(geometry, sourceInfo->bounds);
  }
  return std::make_shared<ProviderShape>(std::move(provider), simplePath);
}

bool AppendSharedGeometries(const vector::VectorResult& result, const VectorSharedCache* previous,
                            const std::unordered_map<uint64_t, SharedSourceInfo>& sourceInfos,
                            std::vector<VectorSharedCache::Slot>* nextSlots,
                            size_t* shapeCacheMisses,
                            std::unordered_map<uint64_t, size_t>* slotIndices,
                            VectorContext* context) {
  const bool canReusePrevious =
      previous != nullptr && previous->slots.size() == result.geometries.size();
  std::unordered_map<const vector::Geometry*, std::shared_ptr<Shape>> shapesByGeometry = {};
  shapesByGeometry.reserve(result.geometries.size());
  nextSlots->reserve(result.geometries.size());
  slotIndices->reserve(result.geometries.size());
  for (size_t index = 0; index < result.geometries.size(); ++index) {
    const auto& entry = result.geometries[index];
    if (entry.geometry == nullptr) {
      return false;
    }
    const auto sourceId = entry.geometry->sourceId();
    const auto& trimIds = entry.geometry->trimIds();
    const VectorSharedCache::Slot* cachedSlot = nullptr;
    if (canReusePrevious) {
      const auto& candidate = previous->slots[index];
      if (IsCachedSlotMatch(candidate, entry.slotId, sourceId, trimIds)) {
        cachedSlot = &candidate;
      }
    }
    std::shared_ptr<const vector::Geometry> slotGeometry = nullptr;
    std::shared_ptr<Shape> shape = nullptr;
    if (cachedSlot != nullptr) {
      slotGeometry = cachedSlot->geometry;
      shape = cachedSlot->shape;
    } else {
      ++(*shapeCacheMisses);
      slotGeometry = entry.geometry;
      auto shapeIt = shapesByGeometry.find(entry.geometry.get());
      if (shapeIt != shapesByGeometry.end()) {
        shape = shapeIt->second;
      } else {
        const auto sourceInfoIt = sourceInfos.find(sourceId);
        const SharedSourceInfo* sourceInfo =
            sourceInfoIt != sourceInfos.end() ? &sourceInfoIt->second : nullptr;
        const bool simple = sourceInfo != nullptr && sourceInfo->simplePath && trimIds.empty();
        const bool hasTemplate =
            sourceInfo != nullptr && sourceInfo->hasSourcePath && trimIds.empty();
        shape = CreateSharedShape(entry.geometry, sourceInfo, hasTemplate, simple);
        if (shape == nullptr) {
          return false;
        }
      }
    }
    shapesByGeometry.emplace(entry.geometry.get(), shape);
    VectorSharedCache::Slot slot = {};
    slot.slotId = entry.slotId;
    slot.sourceId = sourceId;
    slot.trimIds = trimIds;
    auto geometry = std::make_unique<Geometry>();
    geometry->shape = shape;
    geometry->matrix = ToTGFXMatrix(entry.matrix);
    geometry->vectorGeometry = slotGeometry;
    slot.geometry = std::move(slotGeometry);
    slot.shape = std::move(shape);
    nextSlots->push_back(std::move(slot));
    const auto slotIndex = context->geometries.size();
    context->geometries.push_back(std::move(geometry));
    slotIndices->emplace(entry.slotId, slotIndex);
  }
  return true;
}

std::unique_ptr<Painter> CreateSharedPainter(const vector::VectorPaintEntry& paintEntry,
                                             const FillStyle* fillStyle,
                                             const StrokeStyle* strokeStyle,
                                             const std::shared_ptr<Shader>& shader,
                                             const std::shared_ptr<ColorSource>& colorSource) {
  if (fillStyle != nullptr) {
    return MakeFillPainter(shader, colorSource, ToPathFillType(paintEntry.paint.fillRule),
                           fillStyle->blendMode(), paintEntry.alpha, fillStyle->placement());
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
                           std::move(pathEffect), strokeStyle->blendMode(), paintEntry.alpha,
                           strokeStyle->placement());
}

bool AppendSharedPainters(const vector::VectorResult& result,
                          const std::unordered_map<uint64_t, PaintSource>& paintSources,
                          const std::unordered_map<uint64_t, size_t>& slotIndices,
                          VectorContext* context) {
  struct ResolvedPaintSource {
    std::shared_ptr<ColorSource> colorSource = nullptr;
    std::shared_ptr<Shader> shader = nullptr;
  };
  std::unordered_map<uint64_t, ResolvedPaintSource> resolvedSources = {};
  resolvedSources.reserve(result.paints.size());
  context->painters.reserve(result.paints.size());
  for (const auto& paintEntry : result.paints) {
    auto sourceIt = paintSources.find(paintEntry.paint.sourceId);
    if (sourceIt == paintSources.end()) {
      return false;
    }
    const FillStyle* fillStyle = nullptr;
    const StrokeStyle* strokeStyle = nullptr;
    switch (paintEntry.paint.kind) {
      case vector::PaintKind::Fill:
        if (sourceIt->second.fillStyle == nullptr || sourceIt->second.strokeStyle != nullptr) {
          return false;
        }
        fillStyle = sourceIt->second.fillStyle;
        break;
      case vector::PaintKind::Stroke:
        if (sourceIt->second.strokeStyle == nullptr || sourceIt->second.fillStyle != nullptr) {
          return false;
        }
        strokeStyle = sourceIt->second.strokeStyle;
        break;
      default:
        return false;
    }
    if (paintEntry.bindings.empty()) {
      continue;
    }
    const auto sourceId = paintEntry.paint.sourceId;
    auto resolvedIt = resolvedSources.find(sourceId);
    if (resolvedIt == resolvedSources.end()) {
      ResolvedPaintSource resolved = {};
      resolved.colorSource =
          fillStyle != nullptr ? fillStyle->colorSource() : strokeStyle->colorSource();
      if (resolved.colorSource != nullptr) {
        resolved.shader = resolved.colorSource->getShader();
      }
      resolvedIt = resolvedSources.emplace(sourceId, std::move(resolved)).first;
    }
    const auto& resolved = resolvedIt->second;
    if (resolved.colorSource == nullptr || resolved.shader == nullptr) {
      continue;
    }
    auto painter = CreateSharedPainter(paintEntry, fillStyle, strokeStyle, resolved.shader,
                                       resolved.colorSource);
    if (painter == nullptr) {
      return false;
    }
    painter->geometries.reserve(paintEntry.bindings.size());
    painter->innerMatrices.reserve(paintEntry.bindings.size());
    for (const auto& binding : paintEntry.bindings) {
      auto slotIt = slotIndices.find(binding.slotId);
      if (slotIt == slotIndices.end() || slotIt->second >= context->geometries.size()) {
        return false;
      }
      auto* geometry = context->geometries[slotIt->second].get();
      painter->bindGeometry(geometry, ToTGFXMatrix(binding.capturedMatrix));
    }
    context->painters.push_back(std::move(painter));
  }
  return true;
}

}  // namespace

VectorPathProvider::VectorPathProvider(std::shared_ptr<const vector::Geometry> geometry)
    : geometry(std::move(geometry)) {
}

VectorPathProvider::VectorPathProvider(std::shared_ptr<const vector::Geometry> geometry,
                                       Path sourcePath, const Rect& bounds)
    : geometry(std::move(geometry)), sourcePath(std::move(sourcePath)), hasSourcePath(true),
      shapeBounds(bounds), hasBounds(true) {
}

VectorPathProvider::VectorPathProvider(std::shared_ptr<const vector::Geometry> geometry,
                                       const Rect& bounds)
    : geometry(std::move(geometry)), shapeBounds(bounds), hasBounds(true) {
}

Path VectorPathProvider::getPath() const {
  if (geometry == nullptr) {
    return {};
  }
  if (hasSourcePath) {
    (void)geometry->pathGeometry();
    if (geometry->failed()) {
      return {};
    }
    return sourcePath;
  }
  auto pathGeometry = geometry->pathGeometry();
  if (pathGeometry == nullptr) {
    return {};
  }
  Path path = {};
  if (!MakePathFromVectorGeometry(*pathGeometry, &path)) {
    return {};
  }
  PathRef::UpdateShapeInfo(path);
  return path;
}

Rect VectorPathProvider::getBounds() const {
  if (geometry == nullptr) {
    return Rect::MakeEmpty();
  }
  if (hasBounds) {
    return shapeBounds;
  }
  const auto bounds = geometry->bounds();
  return Rect::MakeLTRB(bounds.left, bounds.top, bounds.right, bounds.bottom);
}

PathFillType VectorPathProvider::fillType() const {
  if (geometry == nullptr) {
    return PathFillType::Winding;
  }
  return ToPathFillType(geometry->fillType());
}

bool TryEvaluateVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                             std::shared_ptr<VectorSharedCache>* cache, VectorContext* context) {
  if (cache == nullptr || context == nullptr || !IsSupportedSharedScope(elements, 0)) {
    return false;
  }
  vector::VectorContext sharedContext;
  std::vector<uint64_t> key = {};
  std::vector<Path> keyPaths = {};
  std::vector<VectorSharedCache::Slot> nextSlots = {};
  std::unordered_map<uint64_t, PaintSource> paintSources = {};
  std::unordered_map<uint64_t, SharedSourceInfo> sourceInfos = {};
  SharedVectorIds ids = {};
  SubmitState state = {};
  state.context = &sharedContext;
  state.key = &key;
  state.keyPaths = &keyPaths;
  state.ids = &ids;
  state.paintSources = &paintSources;
  state.sourceInfos = &sourceInfos;
  if (!SubmitScope(elements, &state, 0)) {
    return false;
  }
  auto result = sharedContext.finish();
  if (!result.ok()) {
    return false;
  }

  auto previousCache = *cache;
  const bool keyMatches =
      previousCache != nullptr && previousCache->key == key && previousCache->keyPaths == keyPaths;
  const VectorSharedCache* previous = keyMatches ? previousCache.get() : nullptr;
  size_t shapeCacheMisses = previousCache != nullptr ? previousCache->shapeCacheMisses : 0;
  std::unordered_map<uint64_t, size_t> slotIndices = {};
  context->geometries.reserve(context->geometries.size() + result.geometries.size());
  if (!AppendSharedGeometries(result, previous, sourceInfos, &nextSlots, &shapeCacheMisses,
                              &slotIndices, context)) {
    ClearVectorContext(context);
    return false;
  }
  if (!AppendSharedPainters(result, paintSources, slotIndices, context)) {
    ClearVectorContext(context);
    return false;
  }

  if (*cache == nullptr) {
    *cache = std::make_shared<VectorSharedCache>();
  }
  (*cache)->key = std::move(key);
  (*cache)->keyPaths = std::move(keyPaths);
  (*cache)->slots = std::move(nextSlots);
  (*cache)->shapeCacheMisses = shapeCacheMisses;
  return true;
}

}  // namespace tgfx
