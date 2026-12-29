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

#include "vector/TrimPathPlan.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace tgfx::evaluation {

TrimRangeClass ClassifyTrimRange(float start, float end) {
  if (!std::isfinite(start) || !std::isfinite(end)) {
    return TrimRangeClass::Invalid;
  }
  const float range = end - start;
  if (!std::isfinite(range)) {
    return TrimRangeClass::Invalid;
  }
  if (range >= 1.0f) {
    return TrimRangeClass::Unchanged;
  }
  return TrimRangeClass::NeedsEvaluation;
}

bool PlanContinuousTrim(const std::vector<float>& orderedLengths, float start, float end,
                        std::vector<TrimSlotPlan>* outSlots) {
  if (outSlots == nullptr) {
    return false;
  }
  if (!std::isfinite(start) || !std::isfinite(end)) {
    return false;
  }
  for (const float length : orderedLengths) {
    if (!std::isfinite(length) || length < 0.0f) {
      return false;
    }
  }

  float trimStart = start;
  float trimEnd = end;
  const bool reversed = trimEnd < trimStart;
  if (reversed) {
    trimStart = 1.0f - trimStart;
    trimEnd = 1.0f - trimEnd;
    if (!std::isfinite(trimStart) || !std::isfinite(trimEnd)) {
      return false;
    }
  }
  const float shift = std::floor(trimStart);
  if (!std::isfinite(shift)) {
    return false;
  }
  trimStart -= shift;
  trimEnd -= shift;
  if (!std::isfinite(trimStart) || !std::isfinite(trimEnd)) {
    return false;
  }

  const size_t shapeCount = orderedLengths.size();
  float totalLength = 0;
  for (size_t i = 0; i < shapeCount; ++i) {
    const size_t index = reversed ? (shapeCount - 1 - i) : i;
    const float length = orderedLengths[index];
    if (length <= 0.0f) {
      continue;
    }
    totalLength += length;
    if (!std::isfinite(totalLength)) {
      return false;
    }
  }

  std::vector<TrimSlotPlan> slots(shapeCount);
  if (totalLength <= 0) {
    *outSlots = std::move(slots);
    return true;
  }

  const float trimStartLength = trimStart * totalLength;
  const float trimEndLength = trimEnd * totalLength;
  if (!std::isfinite(trimStartLength) || !std::isfinite(trimEndLength)) {
    return false;
  }

  float addedLength = 0;
  for (size_t i = 0; i < shapeCount; ++i) {
    const size_t index = reversed ? (shapeCount - 1 - i) : i;
    const float shapeLength = orderedLengths[index];
    if (shapeLength <= 0.0f) {
      continue;
    }
    const float shapeStart = addedLength;
    const float shapeEnd = addedLength + shapeLength;
    if (!std::isfinite(shapeEnd)) {
      return false;
    }

    float localStart = 0;
    float localEnd = 0;
    bool hasSegment = false;

    if (trimEndLength <= totalLength) {
      if (trimStartLength < shapeEnd && trimEndLength > shapeStart) {
        localStart = std::max(0.0f, trimStartLength - shapeStart) / shapeLength;
        localEnd = std::min(shapeLength, trimEndLength - shapeStart) / shapeLength;
        hasSegment = true;
      }
    } else {
      const float seg1Start = trimStartLength;
      const float seg1End = totalLength;
      const float seg2Start = 0;
      const float seg2End = trimEndLength - totalLength;
      if (!std::isfinite(seg2End)) {
        return false;
      }
      const bool hasSeg1 = seg1Start < shapeEnd && seg1End > shapeStart;
      const bool hasSeg2 = seg2Start < shapeEnd && seg2End > shapeStart;

      if (hasSeg1 && hasSeg2) {
        localStart = std::max(0.0f, seg1Start - shapeStart) / shapeLength;
        localEnd = std::min(shapeLength, seg2End - shapeStart) / shapeLength + 1.0f;
        hasSegment = true;
      } else if (hasSeg1) {
        localStart = std::max(0.0f, seg1Start - shapeStart) / shapeLength;
        localEnd = std::min(shapeLength, seg1End - shapeStart) / shapeLength;
        hasSegment = true;
      } else if (hasSeg2) {
        localStart = std::max(0.0f, seg2Start - shapeStart) / shapeLength;
        localEnd = std::min(shapeLength, seg2End - shapeStart) / shapeLength;
        hasSegment = true;
      }
    }

    if (hasSegment) {
      if (!std::isfinite(localStart) || !std::isfinite(localEnd)) {
        return false;
      }
      TrimSlotPlan& slot = slots[index];
      slot.action = TrimSlotAction::Apply;
      slot.reverseInput = reversed;
      slot.localStart = localStart;
      slot.localEnd = localEnd;
    } else {
      slots[index].action = TrimSlotAction::Drop;
    }

    addedLength += shapeLength;
    if (!std::isfinite(addedLength)) {
      return false;
    }
  }

  *outSlots = std::move(slots);
  return true;
}

}  // namespace tgfx::evaluation
