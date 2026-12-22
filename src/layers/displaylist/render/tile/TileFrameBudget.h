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

#include <chrono>
#include <cstddef>
#include <unordered_map>

namespace tgfx {
class DrawTask;

struct TileBudgetState {
  std::unordered_map<int, double> baseCosts = {};
  int starveFrames = 0;
};

/**
 * Tracks the per-frame raster time budget of tiled rendering and decides whether a tile task is
 * admitted for drawing.
 */
class TileFrameBudget {
 public:
  // Estimated capture time in microseconds per background footprint, a conservative heuristic for
  // the tree replay a capture costs, used to decide whether an optional tile fits the frame budget.
  static constexpr double CAPTURE_US_PER_FOOTPRINT = 300.0;
  // Frames in a row that may skip every optional tile before one is drawn anyway.
  static constexpr int STARVE_FRAMES = 4;

  TileFrameBudget(float budgetMicroseconds, TileBudgetState* budgetState);

  bool enabled() const {
    return budgetUs > 0.0;
  }

  double elapsedUs() const;

  double remainingUs() const;

  bool exceeded() const;

  double captureCostUs(size_t footprintCount) const;

  bool needsFootprintCount(const DrawTask& task) const;

  bool admitTask(const DrawTask& task, size_t footprintCount);

  void recordBaseTask(int treeLevel, double sampleUs);

  void finishFrame();

 private:
  bool baseTaskFits(int treeLevel, size_t footprintCount) const;

  double budgetUs = 0.0;
  std::chrono::steady_clock::time_point start = {};
  TileBudgetState* state = nullptr;
  bool starving = false;
  bool spent = false;
  bool forced = false;
  int basePicked = 0;
  int baseDrawn = 0;
  int otherPicked = 0;
  int otherDrawn = 0;
};
}  // namespace tgfx
