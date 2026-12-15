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

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>
#include "layers/LayerStyleSource.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"

namespace tgfx {

class Layer;
class LayerStyle;

/**
 * A snapshot of the background image and its offset captured during the capture pass for a
 * specific (Layer, LayerStyle) pair. Consumed during the consume pass from the Base entry of
 * LayerStyleInput::extraSources.
 */
struct BackgroundSnapshotEntry {
  std::shared_ptr<Image> image = nullptr;
  Point offset = Point::Zero();
  // Image pixels and offset are expressed at this layer-local capture density.
  float contentScale = 1.0f;
};

/**
 * Identifies which background snapshot belongs to which layer style. Layer* and LayerStyle* are
 * raw pointers; both are owned by shared_ptr in the layer tree and the map is built and consumed
 * within a single render invocation, so the keys are valid for the map's entire lifetime.
 */
struct BackgroundSnapshotKey {
  Layer* layer = nullptr;
  LayerStyle* style = nullptr;
  // 0 for a non-3D dispatch; otherwise the fragment's traversal index plus one. Only the snapshot
  // entries and their read cursors are keyed per fragment. Dispatch counts, style output and
  // visible bounds remain aggregated by layer and style.
  uint32_t fragmentIndex = 0;

  bool operator==(const BackgroundSnapshotKey& other) const {
    return layer == other.layer && style == other.style && fragmentIndex == other.fragmentIndex;
  }
};

struct BackgroundSnapshotKeyHash {
  std::size_t operator()(const BackgroundSnapshotKey& key) const noexcept {
    auto h1 = std::hash<const void*>{}(key.layer);
    auto h2 = std::hash<const void*>{}(key.style);
    // boost::hash_combine style mix: avoids the trivial collisions of h1 ^ (h2 << 1) when the
    // two pointers share low bits (common for pool-allocated objects). Pick a platform-sized
    // golden ratio so 32-bit builds do not warn about a 64-bit literal narrowing into size_t.
    constexpr std::size_t GoldenRatio = sizeof(std::size_t) >= 8
                                            ? static_cast<std::size_t>(0x9e3779b97f4a7c15ULL)
                                            : static_cast<std::size_t>(0x9e3779b9UL);
    auto hash = h1 ^ (h2 + GoldenRatio + (h1 << 6) + (h1 >> 2));
    auto h3 = std::hash<uint32_t>{}(key.fragmentIndex);
    return hash ^ (h3 + GoldenRatio + (hash << 6) + (hash >> 2));
  }
};

/**
 * Carries background snapshots from the capture pass to the consume pass. Each (Layer, LayerStyle)
 * key maps to a vector (not a single entry), since the same pair can be dispatched more than once
 * within one render. For 3D dispatches, the key includes the stable fragment index, so a tile can
 * skip fragments outside its viewport without shifting another fragment's snapshot. Every dispatch
 * still pushes and reads entries through a cursor that lives on BackgroundConsumer (per-consumer
 * state), so the same snapshot map can be consumed once per tile or shared by partial-cache and
 * on-screen passes.
 *
 * Also caches LayerStyleSource per layer: capture and consume passes walk the same tree, so
 * each layer's content/contour sources are identical between passes. Building the source once in
 * capture and reusing it in consume avoids redundant intermediate renders. LayerStyleSource is
 * not list-ised because, even when a layer is split into multiple fragments, the source is
 * built at most once and read N times — list semantics would offer no value here.
 *
 * Consumers read the snapshots vector through their own readCursors state (per-consumer, stored on
 * the consumer itself), not through the map.
 */
struct BackgroundSnapshotMap {
  std::unordered_map<BackgroundSnapshotKey, std::vector<BackgroundSnapshotEntry>,
                     BackgroundSnapshotKeyHash>
      snapshots = {};
  // Number of dispatches aggregated by {layer, style}, including dispatches whose entry stayed
  // empty. Style-output sharing needs the total across all fragment keys.
  std::unordered_map<BackgroundSnapshotKey, size_t, BackgroundSnapshotKeyHash>
      snapshotDispatchCounts = {};
  std::unordered_map<Layer*, std::unique_ptr<LayerStyleSource>> layerStyleSources = {};
  // True when this frame renders through multiple passes (tiles or dirty rects), which is
  // when caching the style output pays for its rasterization.
  bool multiPass = false;
  // True when the frame's render rects are compact enough for the style output cache to pay off:
  // the cache rasterizes their bounding union once, so it only beats per-pass drawing when that
  // union stays close to the sum of the rects it covers. Scattered dirty rects make the union the
  // whole screen while the per-pass work stays small, which measures several times slower.
  bool styleShareCompact = false;
  // World-space rects this frame actually paints, before capture widens them by
  // maxBackgroundOutset for blur sampling. A style's output is only visible inside these rects, so
  // they bound the shared style output texture to the on-screen size instead of the layer's full
  // content extent, which under zoom can be orders of magnitude larger.
  std::vector<Rect> visibleRects = {};
  // Device size of this frame's render target. The shared style output is rasterized in device
  // space, so this bounds it — anything outside the target is never visible.
  int renderTargetWidth = 0;
  int renderTargetHeight = 0;
  // Style-space visible region per (Layer, LayerStyle) pair, computed during capture. The style
  // space follows the recording the style resolves (geometry, contour fallback or shared
  // content), while every pass in a frame shares it, so one rect per pair bounds the recorded
  // style output for all passes.
  std::unordered_map<BackgroundSnapshotKey, Rect, BackgroundSnapshotKeyHash> styleVisibleBounds =
      {};
  struct StyleOutput {
    std::shared_ptr<Image> image = nullptr;
    Matrix drawMatrix = Matrix::I();
  };
  std::unordered_map<BackgroundSnapshotKey, StyleOutput, BackgroundSnapshotKeyHash> styleOutputs =
      {};
  // World-space rects the cached layer style sources are recorded against: every pass drawing with
  // this map reuses them, so they span all of those passes, widened by maxBackgroundOutset.
  std::vector<Rect> styleSourceRects = {};
  // The density the layer style sources of this map were recorded at, taken from the first source
  // stored. A pass may only add its own sources at the same density, since a consumer draws them
  // back without resampling.
  float styleSourceScale = 0.0f;
};

}  // namespace tgfx
