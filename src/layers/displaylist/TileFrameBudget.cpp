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

#include "layers/displaylist/TileFrameBudget.h"
#include <algorithm>
#include "layers/displaylist/DrawTask.h"

namespace tgfx {
TileFrameBudget::TileFrameBudget(float budgetMicroseconds, TileBudgetState* state)
    : _budgetUs(budgetMicroseconds > 0.0f ? static_cast<double>(budgetMicroseconds) : 0.0),
      _start(std::chrono::steady_clock::now()), _state(state),
      _starving(state != nullptr && state->starveFrames >= STARVE_FRAMES) {
}

double TileFrameBudget::elapsedUs() const {
  return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - _start)
      .count();
}

double TileFrameBudget::remainingUs() const {
  return _budgetUs - elapsedUs();
}

bool TileFrameBudget::exceeded() const {
  return enabled() && elapsedUs() > _budgetUs;
}

double TileFrameBudget::captureCostUs(size_t footprintCount) const {
  return static_cast<double>(footprintCount) * CAPTURE_US_PER_FOOTPRINT;
}

bool TileFrameBudget::baseTaskFits(int treeLevel, size_t footprintCount) const {
  if (!enabled()) {
    return true;
  }
  auto measuredUs = 0.0;
  if (_state != nullptr) {
    auto measured = _state->baseCosts.find(treeLevel);
    if (measured != _state->baseCosts.end()) {
      measuredUs = measured->second;
    }
  }
  auto estimateUs = std::max(captureCostUs(footprintCount), measuredUs);
  return elapsedUs() + estimateUs <= _budgetUs;
}

bool TileFrameBudget::admitTask(const DrawTask& task, size_t footprintCount) {
  if (!task.optional()) {
    return true;
  }
  bool drop = false;
  if (task.isBase()) {
    _basePicked++;
    if (_spent) {
      drop = true;
    } else {
      drop = !baseTaskFits(task.treeLevel(), footprintCount);
      if (drop && _starving && !_forced) {
        _forced = true;
        drop = false;
        _spent = true;
      } else {
        _spent = drop;
      }
    }
  } else {
    _otherPicked++;
    auto overBudget = _spent || exceeded();
    if (!overBudget && enabled() && footprintCount > 0) {
      auto estimateUs = captureCostUs(footprintCount);
      overBudget = estimateUs > remainingUs();
    }
    if (overBudget) {
      if (_otherDrawn > 0 || !_starving || _forced) {
        drop = true;
      } else {
        _forced = true;
      }
    }
  }
  if (drop) {
    return false;
  }
  if (task.isBase()) {
    _baseDrawn++;
  } else {
    _otherDrawn++;
  }
  return true;
}

void TileFrameBudget::recordBaseTask(int treeLevel, double sampleUs) {
  if (_state == nullptr) {
    return;
  }
  auto measured = _state->baseCosts.find(treeLevel);
  if (measured == _state->baseCosts.end()) {
    _state->baseCosts[treeLevel] = sampleUs;
  } else {
    measured->second = (measured->second + sampleUs) * 0.5;
  }
}

void TileFrameBudget::finishFrame() {
  if (_state == nullptr) {
    return;
  }
  if (enabled()) {
    auto picked = _basePicked + _otherPicked;
    auto drawn = _baseDrawn + _otherDrawn;
    _state->starveFrames = picked > 0 && drawn == 0 ? _state->starveFrames + 1 : 0;
  } else {
    _state->starveFrames = 0;
  }
}
}  // namespace tgfx
