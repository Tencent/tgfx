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

#include <cstddef>
#include <cstdint>
#include <vector>

namespace tgfx::evaluation {

enum class TrimRangeClass : uint8_t { Invalid, Unchanged, NeedsEvaluation };
enum class TrimSlotAction : uint8_t { Keep, Drop, Apply };

struct TrimSlotPlan {
  TrimSlotAction action = TrimSlotAction::Keep;
  bool reverseInput = false;
  float localStart = 0;
  float localEnd = 0;
};

TrimRangeClass ClassifyTrimRange(float start, float end);
bool PlanContinuousTrim(const std::vector<float>& orderedLengths, float start, float end,
                        std::vector<TrimSlotPlan>* outSlots);

// Measures every slot, plans the continuous trim and dispatches slots in original order.
// Host supplies slotCount(), measure(index, outLength), drop(index), reverse(index) and
// apply(index, localStart, localEnd); Keep slots are not reported. Returns false when measuring,
// planning or a callback fails without applying any caller-specific cleanup.
template <typename Host>
bool ApplyContinuousTrim(Host* host, float start, float end) {
  if (host == nullptr) {
    return false;
  }
  const size_t slotCount = host->slotCount();
  std::vector<float> lengths(slotCount, 0.0f);
  for (size_t i = 0; i < slotCount; ++i) {
    if (!host->measure(i, &lengths[i])) {
      return false;
    }
  }
  std::vector<TrimSlotPlan> slots = {};
  if (!PlanContinuousTrim(lengths, start, end, &slots) || slots.size() != slotCount) {
    return false;
  }
  for (size_t i = 0; i < slotCount; ++i) {
    const auto& slot = slots[i];
    switch (slot.action) {
      case TrimSlotAction::Keep:
        continue;
      case TrimSlotAction::Drop:
        if (!host->drop(i)) {
          return false;
        }
        break;
      case TrimSlotAction::Apply:
        if (slot.reverseInput && !host->reverse(i)) {
          return false;
        }
        if (!host->apply(i, slot.localStart, slot.localEnd)) {
          return false;
        }
        break;
      default:
        return false;
    }
  }
  return true;
}

}  // namespace tgfx::evaluation
