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

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>
#include "tgfx/core/Path.h"
#include "tgfx/core/Shape.h"
#include "tgfx/layers/vectors/VectorElement.h"
#include "vector/VectorLayout.h"

namespace tgfx {

class VectorContext;
struct VectorSharedRecipe;

/**
 * Counters shared by a cache and its immutable recipes. Atomic so recipes materialized from
 * rendering threads can update them safely. geometryMeasureCount increments once at the first
 * length computation attempt of each recipe; recipePathBuildCount increments once at the first
 * path materialization attempt of each recipe, including attempts that fail or yield an empty path.
 */
struct VectorSharedCounters {
  std::atomic<size_t> geometryMeasureCount{0};
  std::atomic<size_t> recipePathBuildCount{0};
};

/**
 * Per-layer cache shared by consecutive TryEvaluateVectorShared calls. key and keyPaths cover local
 * geometry and modifier structure only. slots reuse the previous Shape and recipe identities while
 * that structure and slot metadata match. recipes holds every immutable recipe used by the
 * evaluation in creation order, including measured base recipes and final slot recipes. counters
 * accumulates measurement and path build counts across cache generations; shapeCacheMisses
 * accumulates slot reuse misses across successful evaluations.
 */
struct VectorSharedCache {
  struct Slot {
    uint64_t instanceId = 0;
    uint64_t geometryId = 0;
    std::vector<vector::TrimStep> trims = {};
    std::vector<vector::RepeaterCopyStep> copies = {};
    std::shared_ptr<const VectorSharedRecipe> recipe = nullptr;
    std::shared_ptr<Shape> shape = nullptr;
  };

  std::vector<uint64_t> key = {};
  std::vector<Path> keyPaths = {};
  std::vector<Slot> slots = {};
  std::vector<std::shared_ptr<const VectorSharedRecipe>> recipes = {};
  std::shared_ptr<VectorSharedCounters> counters = nullptr;
  size_t shapeCacheMisses = 0;
};

/**
 * Evaluates elements through tgfx::vector::VectorLayout when every enabled element is one of
 * Rectangle, Ellipse, ShapePath, Polystar, FillStyle, StrokeStyle, TrimPath, Repeater, or a
 * VectorGroup nested within evaluation::MaxVectorScopeDepth. Disabled and null elements are
 * skipped. Any enabled Text, TextPath, TextModifier, MergePath, RoundCorner, unknown type or
 * over-deep group rejects the whole layer: the function returns false without changing cache and
 * leaves context cleared so the caller runs the original VectorElement::apply path.
 *
 * The cache key records local geometry and modifier structure only: Rectangle and Ellipse
 * parameters including position, Polystar parameters, ShapePath reversed and content in keyPaths,
 * TrimPath range and type, Repeater copies/offset/order, and group begin/end markers. FillStyle and
 * StrokeStyle fields, group matrix/alpha, and Repeater anchor/position/rotation/scale/alpha stay
 * out of the key. Slots reuse the previous Shape and recipe when key and keyPaths match and the
 * slot instanceId, geometryId, trims and copies match; otherwise a fresh ProviderShape over a
 * provider for the slot recipe is created, keeping an independent Shape identity per slot even
 * when slots share a recipe, and shapeCacheMisses increases. Recipes materialize their path lazily
 * and cache it once for every slot reusing that recipe. Painters are rebuilt for every evaluation
 * from the current paint entries, color sources and bindings.
 *
 * Returns false, clears context and leaves cache unchanged when collection, layout evaluation,
 * trailing repeater expansion, recipe creation or painter creation fails. On success a new cache
 * holding the current key, slots, recipes, counters and accumulated misses is assigned to cache.
 * @param elements root element list of one layer or group scope.
 * @param cache layer-owned cache shared across evaluations.
 * @param context newly created TGFX vector context to populate on success.
 */
bool TryEvaluateVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                             std::shared_ptr<VectorSharedCache>* cache, VectorContext* context);

}  // namespace tgfx
