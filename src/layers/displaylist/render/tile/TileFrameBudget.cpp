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

#include "layers/displaylist/render/tile/TileFrameBudget.h"
#include <algorithm>
#include "layers/displaylist/render/tile/DrawTask.h"

namespace tgfx {
TileFrameBudget::TileFrameBudget(float budgetMicroseconds, TileBudgetState* budgetState)
    : budgetUs(budgetMicroseconds > 0.0f ? static_cast<double>(budgetMicroseconds) : 0.0),
      start(std::chrono::steady_clock::now()), state(budgetState),
      starving(budgetState != nullptr && budgetState->starveFrames >= STARVE_FRAMES) {
}

double TileFrameBudget::elapsedUs() const {
  return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start)
      .count();
}

double TileFrameBudget::remainingUs() const {
  return budgetUs - elapsedUs();
}

bool TileFrameBudget::exceeded() const {
  return enabled() && elapsedUs() > budgetUs;
}

double TileFrameBudget::captureCostUs(size_t footprintCount) const {
  return static_cast<double>(footprintCount) * CAPTURE_US_PER_FOOTPRINT;
}

bool TileFrameBudget::baseTaskFits(int treeLevel, size_t footprintCount) const {
  if (!enabled()) {
    return true;
  }
  auto measuredUs = 0.0;
  if (state != nullptr) {
    auto measured = state->baseCosts.find(treeLevel);
    if (measured != state->baseCosts.end()) {
      measuredUs = measured->second;
    }
  }
  auto estimateUs = std::max(captureCostUs(footprintCount), measuredUs);
  return elapsedUs() + estimateUs <= budgetUs;
}

bool TileFrameBudget::needsFootprintCount(const DrawTask& task) const {
  if (!enabled() || spent) {
    return false;
  }
  return task.isBase() || !exceeded();
}

bool TileFrameBudget::admitTask(const DrawTask& task, size_t footprintCount) {
  if (!task.optional()) {
    return true;
  }
  bool drop = false;
  if (task.isBase()) {
    basePicked++;
    if (spent) {
      drop = true;
    } else {
      drop = !baseTaskFits(task.treeLevel(), footprintCount);
      if (drop && starving && !forced) {
        forced = true;
        drop = false;
        spent = true;
      } else {
        spent = drop;
      }
    }
  } else {
    otherPicked++;
    auto overBudget = spent || exceeded();
    if (!overBudget && enabled() && footprintCount > 0) {
      auto estimateUs = captureCostUs(footprintCount);
      overBudget = estimateUs > remainingUs();
    }
    if (overBudget) {
      if (otherDrawn > 0 || !starving || forced) {
        drop = true;
      } else {
        forced = true;
      }
    }
  }
  if (drop) {
    return false;
  }
  if (task.isBase()) {
    baseDrawn++;
  } else {
    otherDrawn++;
  }
  return true;
}

void TileFrameBudget::recordBaseTask(int treeLevel, double sampleUs) {
  if (state == nullptr) {
    return;
  }
  auto measured = state->baseCosts.find(treeLevel);
  if (measured == state->baseCosts.end()) {
    state->baseCosts[treeLevel] = sampleUs;
  } else {
    measured->second = (measured->second + sampleUs) * 0.5;
  }
}

void TileFrameBudget::finishFrame() {
  if (state == nullptr) {
    return;
  }
  if (enabled()) {
    auto picked = basePicked + otherPicked;
    auto drawn = baseDrawn + otherDrawn;
    state->starveFrames = picked > 0 && drawn == 0 ? state->starveFrames + 1 : 0;
  } else {
    state->starveFrames = 0;
  }
}
}  // namespace tgfx
