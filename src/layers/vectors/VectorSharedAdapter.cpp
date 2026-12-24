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
#include "tgfx/core/PathGeometry.h"
#include "tgfx/layers/vectors/FillStyle.h"
#include "tgfx/layers/vectors/Polystar.h"
#include "tgfx/layers/vectors/Repeater.h"
#include "tgfx/layers/vectors/TrimPath.h"
#include "tgfx/layers/vectors/VectorGroup.h"
#include "vector/VectorScope.h"

namespace tgfx {

struct VectorSharedCache {
  struct Slot {
    uint64_t slotId = 0;
    uint64_t sourceId = 0;
    std::vector<uint64_t> trimIds = {};
    std::shared_ptr<Shape> shape = nullptr;
  };

  std::vector<uint64_t> key = {};
  std::vector<Slot> slots = {};
};

namespace {

// The cache key records geometry, modifiers and group transforms only. Paint values and
// group/copy alpha stay out so paint-only changes keep reusing the cached slot Shapes.
static constexpr uint64_t KEY_MARKER_POLYSTAR = 1;
static constexpr uint64_t KEY_MARKER_TRIM = 2;
static constexpr uint64_t KEY_MARKER_REPEATER = 3;
static constexpr uint64_t KEY_MARKER_GROUP = 4;

struct SharedVectorIds {
  uint64_t nextShape = 1;
  uint64_t nextFill = 1;
  uint64_t nextTrim = 1;
  uint64_t nextRepeater = 1;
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

void AppendMatrix(std::vector<uint64_t>* key, const vector::Matrix& matrix) {
  AppendFloat(key, matrix.scaleX);
  AppendFloat(key, matrix.skewX);
  AppendFloat(key, matrix.translateX);
  AppendFloat(key, matrix.skewY);
  AppendFloat(key, matrix.scaleY);
  AppendFloat(key, matrix.translateY);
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
  AppendFloat(key, repeater->anchor().x);
  AppendFloat(key, repeater->anchor().y);
  AppendFloat(key, repeater->position().x);
  AppendFloat(key, repeater->position().y);
  AppendFloat(key, repeater->rotation());
  AppendFloat(key, repeater->scale().x);
  AppendFloat(key, repeater->scale().y);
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

bool CollectSharedScopeCapabilities(const std::vector<std::shared_ptr<VectorElement>>& elements,
                                    size_t depth, bool* hasPolystar, bool* hasEffectiveModifier,
                                    bool* hasGeometry) {
  for (const auto& element : elements) {
    if (element == nullptr || !element->enabled()) {
      continue;
    }
    switch (element->type()) {
      case VectorElement::Type::Polystar:
        *hasPolystar = true;
        *hasGeometry = true;
        break;
      case VectorElement::Type::FillStyle:
        break;
      case VectorElement::Type::TrimPath:
      case VectorElement::Type::Repeater:
        if (*hasGeometry) {
          *hasEffectiveModifier = true;
        }
        break;
      case VectorElement::Type::VectorGroup: {
        if (depth >= evaluation::MaxVectorScopeDepth) {
          return false;
        }
        const auto* group = static_cast<const VectorGroup*>(element.get());
        bool childHasGeometry = false;
        if (!CollectSharedScopeCapabilities(group->elements(), depth + 1, hasPolystar,
                                            hasEffectiveModifier, &childHasGeometry)) {
          return false;
        }
        if (childHasGeometry) {
          *hasGeometry = true;
        }
        break;
      }
      default:
        return false;
    }
  }
  return true;
}

bool RequiresSharedVectorEvaluation(const std::vector<std::shared_ptr<VectorElement>>& elements) {
  bool hasPolystar = false;
  bool hasEffectiveModifier = false;
  bool hasGeometry = false;
  if (!CollectSharedScopeCapabilities(elements, 0, &hasPolystar, &hasEffectiveModifier,
                                      &hasGeometry)) {
    return false;
  }
  return hasPolystar && hasEffectiveModifier;
}

bool SubmitScope(const std::vector<std::shared_ptr<VectorElement>>& elements,
                 vector::VectorContext* sharedContext, std::vector<uint64_t>* key,
                 SharedVectorIds* ids, std::unordered_map<uint64_t, const FillStyle*>* fillStyles) {
  const vector::Matrix identity = {};
  for (const auto& element : elements) {
    if (element == nullptr || !element->enabled()) {
      continue;
    }
    switch (element->type()) {
      case VectorElement::Type::Polystar: {
        const auto* polystar = static_cast<const Polystar*>(element.get());
        AppendPolystarKey(polystar, key);
        const auto id = ids->nextShape++;
        if (sharedContext->addPolystar(ToPolystarGeometry(polystar), identity, id) !=
            vector::VectorStatus::Ok) {
          return false;
        }
        break;
      }
      case VectorElement::Type::FillStyle: {
        const auto* fillStyle = static_cast<const FillStyle*>(element.get());
        const auto id = ids->nextFill++;
        fillStyles->emplace(id, fillStyle);
        vector::PaintToken token = {};
        token.sourceId = id;
        token.kind = vector::PaintKind::Fill;
        token.alpha = fillStyle->alpha();
        token.fillRule = ToEvaluationFillRule(fillStyle->fillRule());
        if (sharedContext->addFill(token) != vector::VectorStatus::Ok) {
          return false;
        }
        break;
      }
      case VectorElement::Type::TrimPath: {
        const auto* trimPath = static_cast<const TrimPath*>(element.get());
        AppendTrimKey(trimPath, key);
        const auto id = ids->nextTrim++;
        const auto kind = trimPath->trimType() == TrimPathType::Continuous
                              ? vector::TrimKind::Continuous
                              : vector::TrimKind::Separate;
        if (sharedContext->trimPath(trimPath->start(), trimPath->end(), trimPath->offset(), kind,
                                    id) != vector::VectorStatus::Ok) {
          return false;
        }
        break;
      }
      case VectorElement::Type::Repeater: {
        const auto* repeater = static_cast<const Repeater*>(element.get());
        AppendRepeaterKey(repeater, key);
        const auto id = ids->nextRepeater++;
        const auto order = repeater->order() == RepeaterOrder::BelowOriginal
                               ? evaluation::RepeaterOrder::BelowOriginal
                               : evaluation::RepeaterOrder::AboveOriginal;
        if (sharedContext->repeat(ToRepeaterCopyValues(repeater), order, id) !=
            vector::VectorStatus::Ok) {
          return false;
        }
        break;
      }
      case VectorElement::Type::VectorGroup: {
        auto* group = static_cast<VectorGroup*>(element.get());
        const auto groupMatrix = ToVectorMatrix(group->getMatrix());
        AppendWord(key, KEY_MARKER_GROUP);
        AppendMatrix(key, groupMatrix);
        if (sharedContext->beginGroup(groupMatrix, group->alpha()) != vector::VectorStatus::Ok) {
          return false;
        }
        if (!SubmitScope(group->elements(), sharedContext, key, ids, fillStyles)) {
          return false;
        }
        if (sharedContext->endGroup() != vector::VectorStatus::Ok) {
          return false;
        }
        break;
      }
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

std::shared_ptr<Shape> FindCachedShape(const VectorSharedCache* previous, size_t index,
                                       uint64_t slotId, uint64_t sourceId,
                                       const std::vector<uint64_t>& trimIds) {
  if (previous == nullptr || index >= previous->slots.size()) {
    return nullptr;
  }
  const auto& slot = previous->slots[index];
  if (slot.slotId != slotId || slot.sourceId != sourceId || slot.trimIds != trimIds) {
    return nullptr;
  }
  return slot.shape;
}

}  // namespace

VectorPathProvider::VectorPathProvider(std::shared_ptr<const vector::Geometry> geometry)
    : geometry(std::move(geometry)) {
}

Path VectorPathProvider::getPath() const {
  if (geometry == nullptr) {
    return {};
  }
  auto pathGeometry = geometry->pathGeometry();
  if (pathGeometry == nullptr) {
    return {};
  }
  Path path = {};
  if (!MakePathFromVectorGeometry(*pathGeometry, &path)) {
    return {};
  }
  return path;
}

Rect VectorPathProvider::getBounds() const {
  if (geometry == nullptr) {
    return Rect::MakeEmpty();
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
  if (cache == nullptr || context == nullptr || !RequiresSharedVectorEvaluation(elements)) {
    return false;
  }
  vector::VectorContext sharedContext;
  std::vector<uint64_t> key = {};
  std::unordered_map<uint64_t, const FillStyle*> fillStyles = {};
  SharedVectorIds ids = {};
  if (!SubmitScope(elements, &sharedContext, &key, &ids, &fillStyles)) {
    return false;
  }
  auto result = sharedContext.finish();
  if (!result.ok()) {
    return false;
  }
  // FillPainter reads the shape path to get bounds, so a failed shared geometry would otherwise
  // look like a legal empty outline; reject the scope and let the original element path draw
  // instead. Geometry::failed() materializes lazily, so cached Shapes skip the check.
  for (const auto& entry : result.geometries) {
    if (entry.geometry == nullptr) {
      return false;
    }
  }

  const VectorSharedCache* previous =
      *cache != nullptr && (*cache)->key == key ? cache->get() : nullptr;
  std::vector<VectorSharedCache::Slot> nextSlots = {};
  nextSlots.reserve(result.geometries.size());
  std::unordered_map<uint64_t, size_t> slotIndices = {};
  slotIndices.reserve(result.geometries.size());
  for (size_t i = 0; i < result.geometries.size(); ++i) {
    slotIndices.emplace(result.geometries[i].slotId, i);
  }

  context->geometries.reserve(result.geometries.size());
  context->painters.reserve(result.paints.size());
  // An unchanged key yields deterministic slots, so a matching slot index reuses its cached Shape;
  // slots sharing one immutable Geometry also share one Shape.
  std::unordered_map<const vector::Geometry*, std::shared_ptr<Shape>> shapesByGeometry = {};
  shapesByGeometry.reserve(result.geometries.size());
  for (size_t i = 0; i < result.geometries.size(); ++i) {
    const auto& entry = result.geometries[i];
    const auto sourceId = entry.geometry->sourceId();
    const auto& trimIds = entry.geometry->trimIds();
    std::shared_ptr<Shape> shape = nullptr;
    auto shapeIt = shapesByGeometry.find(entry.geometry.get());
    if (shapeIt != shapesByGeometry.end()) {
      shape = shapeIt->second;
    }
    if (shape == nullptr) {
      shape = FindCachedShape(previous, i, entry.slotId, sourceId, trimIds);
    }
    if (shape == nullptr) {
      if (entry.geometry->failed()) {
        ClearVectorContext(context);
        return false;
      }
      auto provider = std::make_shared<VectorPathProvider>(entry.geometry);
      shape = Shape::MakeFrom(std::move(provider));
      if (shape == nullptr) {
        ClearVectorContext(context);
        return false;
      }
    }
    shapesByGeometry.emplace(entry.geometry.get(), shape);
    VectorSharedCache::Slot slot = {};
    slot.slotId = entry.slotId;
    slot.sourceId = sourceId;
    slot.trimIds = trimIds;
    slot.shape = shape;
    nextSlots.push_back(std::move(slot));
    auto geometry = std::make_unique<Geometry>();
    geometry->shape = std::move(shape);
    geometry->matrix = ToTGFXMatrix(entry.matrix);
    context->geometries.push_back(std::move(geometry));
  }

  struct ResolvedFill {
    std::shared_ptr<ColorSource> colorSource = nullptr;
    std::shared_ptr<Shader> shader = nullptr;
  };
  std::unordered_map<uint64_t, ResolvedFill> resolvedFills = {};
  resolvedFills.reserve(result.paints.size());
  for (const auto& paintEntry : result.paints) {
    if (paintEntry.paint.kind != vector::PaintKind::Fill) {
      ClearVectorContext(context);
      return false;
    }
    auto fillIt = fillStyles.find(paintEntry.paint.sourceId);
    if (fillIt == fillStyles.end() || fillIt->second == nullptr) {
      ClearVectorContext(context);
      return false;
    }
    if (paintEntry.bindings.empty()) {
      continue;
    }
    const auto sourceId = paintEntry.paint.sourceId;
    auto resolvedIt = resolvedFills.find(sourceId);
    if (resolvedIt == resolvedFills.end()) {
      ResolvedFill resolved = {};
      resolved.colorSource = fillIt->second->colorSource();
      if (resolved.colorSource != nullptr) {
        resolved.shader = resolved.colorSource->getShader();
      }
      resolvedIt = resolvedFills.emplace(sourceId, std::move(resolved)).first;
    }
    if (resolvedIt->second.colorSource == nullptr || resolvedIt->second.shader == nullptr) {
      continue;
    }
    auto painter =
        MakeFillPainter(resolvedIt->second.shader, resolvedIt->second.colorSource,
                        ToPathFillType(fillIt->second->fillRule()), fillIt->second->blendMode(),
                        paintEntry.alpha, fillIt->second->placement());
    painter->geometries.reserve(paintEntry.bindings.size());
    painter->innerMatrices.reserve(paintEntry.bindings.size());
    for (const auto& binding : paintEntry.bindings) {
      auto slotIt = slotIndices.find(binding.slotId);
      if (slotIt == slotIndices.end() || slotIt->second >= context->geometries.size()) {
        ClearVectorContext(context);
        return false;
      }
      auto* geometry = context->geometries[slotIt->second].get();
      painter->bindGeometry(geometry, ToTGFXMatrix(binding.capturedMatrix));
    }
    context->painters.push_back(std::move(painter));
  }

  if (*cache == nullptr) {
    *cache = std::make_shared<VectorSharedCache>();
  }
  (*cache)->key = std::move(key);
  (*cache)->slots = std::move(nextSlots);
  return true;
}

}  // namespace tgfx
