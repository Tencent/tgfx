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

class LayerRecorder;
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
 * geometry and modifier structure only. Native outline recipes can also be reused after a key
 * change when the source Shape and trim steps still match. Slots preserve Shape identity when
 * their recipe and instance metadata match. Shape slots carry one independent ProviderShape per slot
 * over the slot recipe; text slots keep the recipe and leave shape empty so painter glyph runs read
 * the geometry text directly. recipes holds every immutable recipe used by the evaluation in
 * creation order, including measured base recipes and final slot recipes. counters accumulates
 * measurement and path build counts across cache generations; shapeCacheMisses accumulates slot
 * reuse misses across successful evaluations.
 */
struct VectorSharedCache {
  struct Slot {
    uint64_t instanceId = 0;
    uint64_t geometryId = 0;
    std::vector<vector::TrimStep> trims = {};
    std::vector<vector::RepeaterCopyStep> copies = {};
    std::shared_ptr<const VectorSharedRecipe> recipe = nullptr;
    std::shared_ptr<Shape> shape = nullptr;
    bool textSlot = false;
  };

  std::vector<uint64_t> key = {};
  std::vector<Path> keyPaths = {};
  std::vector<Slot> slots = {};
  std::vector<std::shared_ptr<const VectorSharedRecipe>> recipes = {};
  std::shared_ptr<VectorSharedCounters> counters = nullptr;
  size_t shapeCacheMisses = 0;
  // Peak temporary Geometry and Painter counts during recording; retained slots are separate.
  size_t peakRecordingGeometries = 0;
  size_t peakRecordingPainters = 0;
};

/**
 * Evaluates elements through tgfx::vector::VectorLayout for Rectangle, Ellipse, ShapePath,
 * Polystar, Text, FillStyle, StrokeStyle, TrimPath, RoundCorner, MergePath, TextPath, TextModifier,
 * Repeater and VectorGroup nested within evaluation::MaxVectorScopeDepth. Disabled and null
 * elements are skipped. Geometry elements are applied to a temporary VectorContext so their native
 * Shape, TextBlob and glyphs are reused: Polystar keeps its lazy ProviderShape, text keeps text
 * blobs or glyphs, and outlines are resolved only when a trim, round corner or merge needs a path.
 * Modifier and merge hosts reuse the element apply algorithms through a temporary VectorContext.
 * Layout copies stream through VisitVectorLayoutResult; no flattened geometry or style list is
 * built. Modifier and merge results register derived geometry sources from a deterministic
 * per-evaluation counter, so identical structures keep identical geometry ids across evaluations.
 *
 * The cache key records local geometry and modifier structure: Rectangle and Ellipse parameters
 * including position, Polystar parameters, ShapePath and TextPath paths in keyPaths, Text blob
 * pointer and anchors, RoundCorner radius, MergePath mode, TextPath properties, TextModifier
 * public properties and selector mode/weight, TrimPath range and type, Repeater
 * copies/offset/order, and group begin/end markers. MergePath and TextPath also record the element,
 * group and repeater transforms applied to their input slots because they consume input matrices.
 * TextModifier with a non-empty selector list appends a per-evaluation nonce: TextSelector
 * subclasses expose no RTTI-independent state query, so those layers rebuild instead of risking
 * stale selector reuse. FillStyle and StrokeStyle fields, group matrix/alpha and repeater pose stay
 * out of the key unless consumed as above, so paint-only and pose-only changes keep reusing Shape
 * and recipe identities. A slot reuses the previous Shape if its recipe, instanceId, geometryId,
 * trims, copies and slot kind match; otherwise shapeCacheMisses increases
 * and a shape slot gets a fresh ProviderShape over its recipe, keeping an independent Shape
 * identity per slot even when slots share a recipe. Recipes materialize their path lazily and cache
 * it once for every slot reusing that recipe. Text slots clone their source geometry template per
 * evaluation so painter glyph runs read text directly. Painters are rebuilt for every evaluation
 * from the current paint entries, color sources and bindings.
 *
 * Returns false, clears context and leaves cache unchanged when collection, layout evaluation,
 * modifier or merge host evaluation, result validation, trailing repeat traversal, recipe creation
 * or painter creation fails. On success a new cache holding the current key, slots, recipes,
 * counters and accumulated misses is assigned to cache.
 * @param elements root element list of one layer or group scope.
 * @param cache layer-owned cache shared across evaluations.
 * @param context newly created TGFX vector context to populate on success.
 */
bool TryEvaluateVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                             std::shared_ptr<VectorSharedCache>* cache, VectorContext* context);

// Records shared layout one copy at a time. The caller owns the staging recorder and must discard
// it if evaluation fails; the cache is only replaced on success.
bool TryRecordVectorShared(const std::vector<std::shared_ptr<VectorElement>>& elements,
                           std::shared_ptr<VectorSharedCache>* cache, LayerRecorder* staging);

// Records a fully materialized context, including geometry no painter captured.
void RecordVectorContext(VectorContext* context, LayerRecorder* recorder);

}  // namespace tgfx
