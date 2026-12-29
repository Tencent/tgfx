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
void DrawOp::prepare(ResourceAllocator* resources) {
  onPrepareResources(resources);
  for (const auto& color : colors) {
    if (color) {
      color->prepare(resources);
    }
  }
  for (const auto& coverage : coverages) {
    if (coverage) {
      coverage->prepare(resources);
    }
  }
  if (xferProcessor) {
    xferProcessor->prepare(resources);
  }
}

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

namespace {

bool ComputeBudgetWindow(const ImageSamplingInfo& info, int maxDimension, Rect* window) {
  if (maxDimension <= 0 || info.imageSize.width <= 0 || info.imageSize.height <= 0) {
    return false;
  }
  auto w = info.drawRect;
  if (info.uvMatrix.has_value()) {
    w = info.uvMatrix->mapRect(w);
  }
  if (w.isEmpty()) {
    return false;
  }
  if (info.sampling.minFilterMode == FilterMode::Linear ||
      info.sampling.magFilterMode == FilterMode::Linear) {
    // Keep a one-texel halo so bilinear reads near the draw edge do not clamp to the baked border.
    w.outset(1.0f, 1.0f);
  }
  const auto imageBounds = Rect::MakeWH(static_cast<float>(info.imageSize.width),
                                        static_cast<float>(info.imageSize.height));
  if (!w.intersect(imageBounds)) {
    return false;
  }
  w.roundOut();
  if (w.width() < 1.0f || w.height() < 1.0f || w.width() > static_cast<float>(maxDimension) ||
      w.height() > static_cast<float>(maxDimension)) {
    return false;
  }
  *window = w;
  return true;
}

}  // namespace

DrawOp::BudgetCandidate DrawOp::findBudgetCandidate(size_t offscreenBudget, int maxDimension) {
  BudgetCandidate best;
  for (auto& slot : colors) {
    FindBestCandidateInSlot(&slot, offscreenBudget, maxDimension, &best);
  }
  for (auto& slot : coverages) {
    FindBestCandidateInSlot(&slot, offscreenBudget, maxDimension, &best);
  }
  return best;
}

void DrawOp::FindBestCandidateInSlot(PlacementPtr<FragmentProcessor>* slot, size_t offscreenBudget,
                                     int maxDimension, BudgetCandidate* best) {
  if (slot == nullptr || slot->get() == nullptr) {
    return;
  }
  auto* current = slot->get();
  const auto cost = current->estimatedTotalTextureSamplers();
  // Cached subtree cost is an upper bound on descendant costs. Use '<' so equal-cost candidates
  // are still visited and later post-order nodes win ties; costs above offscreenBudget are not
  // pruned because a descendant may fit the offscreen budget.
  if (cost <= 1 || (best->slot != nullptr && cost < best->cost)) {
    return;
  }
  const auto childCount = current->numChildProcessors();
  for (size_t i = 0; i < childCount; ++i) {
    FindBestCandidateInSlot(&current->childProcessors[i], offscreenBudget, maxDimension, best);
  }
  if (cost > offscreenBudget) {
    return;
  }
  const auto* info = current->getImageSamplingInfo();
  if (info == nullptr || !info->canRasterize) {
    return;
  }
  Rect window = {};
  if (!ComputeBudgetWindow(*info, maxDimension, &window)) {
    return;
  }
  best->slot = slot;
  best->cost = cost;
  best->window = window;
}

void DrawOp::replaceCandidateSlot(PlacementPtr<FragmentProcessor>* slot,
                                  PlacementPtr<FragmentProcessor> replacement) {
  DEBUG_ASSERT(slot != nullptr);
  *slot = std::move(replacement);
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
