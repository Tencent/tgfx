/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "DrawOp.h"
#include <algorithm>
#include "core/utils/MathExtra.h"
#include "gpu/OriginFlip.h"

namespace tgfx {
void DrawOp::applyScissor(RenderPass* renderPass, RenderTarget* renderTarget) const {
  if (scissorRect.isEmpty()) {
    renderPass->setScissorRect(0, 0, renderTarget->width(), renderTarget->height());
    return;
  }
  // scissorRect lives in canvas top-left device space. Flip it into the backend's scissor
  // origin space just before handing off — GL windows use BottomLeft and expect the flipped
  // rect, other backends (Metal/Vulkan/WebGPU) keep TopLeft and the helper is a no-op.
  auto flipped = scissorRect;
  FlipYIfNeeded(&flipped, renderTarget);
  // roundOut + clamp to rt extent: partial-pixel truncation drops geometry; out-of-bounds
  // scissors are silently rejected by some drivers.
  int scissorX = std::max(0, FloatFloorToInt(flipped.left));
  int scissorY = std::max(0, FloatFloorToInt(flipped.top));
  int scissorRight = std::min(renderTarget->width(), FloatCeilToInt(flipped.right));
  int scissorBottom = std::min(renderTarget->height(), FloatCeilToInt(flipped.bottom));
  int scissorWidth = std::max(0, scissorRight - scissorX);
  int scissorHeight = std::max(0, scissorBottom - scissorY);
  renderPass->setScissorRect(scissorX, scissorY, scissorWidth, scissorHeight);
}

size_t DrawOp::fragmentSamplerCount(size_t dstSamplerCount) const {
  size_t total = extraSamplerCount() + dstSamplerCount;
  for (const auto& fp : colors) {
    if (fp) {
      total += fp->estimatedTotalTextureSamplers();
    }
  }
  for (const auto& fp : coverages) {
    if (fp) {
      total += fp->estimatedTotalTextureSamplers();
    }
  }
  return total;
}

std::optional<DrawOp::BudgetCandidate> DrawOp::findBudgetCandidate(size_t offscreenBudget,
                                                                   int maxDimension) const {
  std::optional<BudgetCandidate> best;
  auto searchSlots = [&](const std::vector<PlacementPtr<FragmentProcessor>>& slots,
                         bool isCoverage) {
    for (size_t i = 0; i < slots.size(); ++i) {
      if (slots[i] == nullptr) {
        continue;
      }
      FragmentProcessor::BudgetCandidate candidate;
      if (!slots[i]->findBudgetCandidate(offscreenBudget, maxDimension, &candidate)) {
        continue;
      }
      if (!best.has_value() || candidate.cost >= best->cost) {
        BudgetCandidate chosen;
        chosen.isCoverage = isCoverage;
        chosen.slotIndex = i;
        chosen.cost = candidate.cost;
        chosen.window = candidate.window;
        chosen.path = std::move(candidate.path);
        best = std::move(chosen);
      }
    }
  };
  searchSlots(colors, false);
  searchSlots(coverages, true);
  return best;
}

const FragmentProcessor* DrawOp::budgetCandidateFP(const BudgetCandidate& candidate) const {
  const auto& slots = candidate.isCoverage ? coverages : colors;
  if (candidate.slotIndex >= slots.size()) {
    return nullptr;
  }
  const FragmentProcessor* fp = slots[candidate.slotIndex].get();
  for (const auto index : candidate.path) {
    if (fp == nullptr) {
      return nullptr;
    }
    fp = fp->childProcessor(index);
  }
  return fp;
}

PlacementPtr<FragmentProcessor> DrawOp::takeBudgetCandidate(const BudgetCandidate& candidate) {
  auto& slots = candidate.isCoverage ? coverages : colors;
  DEBUG_ASSERT(candidate.slotIndex < slots.size() && slots[candidate.slotIndex] != nullptr);
  PlacementPtr<FragmentProcessor> detached = nullptr;
  if (candidate.path.empty()) {
    detached = std::move(slots[candidate.slotIndex]);
  } else {
    detached = slots[candidate.slotIndex]->takeChildAtPath(candidate.path);
  }
  recomputeFPSamplers();
  return detached;
}

void DrawOp::replaceBudgetCandidate(const BudgetCandidate& candidate,
                                    PlacementPtr<FragmentProcessor> replacement) {
  auto& slots = candidate.isCoverage ? coverages : colors;
  DEBUG_ASSERT(candidate.slotIndex < slots.size());
  if (candidate.path.empty()) {
    slots[candidate.slotIndex] = std::move(replacement);
  } else {
    DEBUG_ASSERT(slots[candidate.slotIndex] != nullptr);
    slots[candidate.slotIndex]->placeChildAtPath(candidate.path, std::move(replacement));
  }
  recomputeFPSamplers();
}

void DrawOp::recomputeFPSamplers() {
  for (auto& fp : colors) {
    if (fp) {
      fp->recomputeChildSamplers();
    }
  }
  for (auto& fp : coverages) {
    if (fp) {
      fp->recomputeChildSamplers();
    }
  }
}
}  // namespace tgfx
