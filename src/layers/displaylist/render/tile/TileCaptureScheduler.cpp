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
#include "layers/displaylist/render/tile/TileCaptureScheduler.h"
#include <memory>
#include <utility>
#include <vector>
#include "core/utils/MathExtra.h"
#include "layers/CrossPassCache.h"
#include "layers/displaylist/DisplayListGeometry.h"
#include "layers/displaylist/render/BackgroundHelper.h"
#include "layers/displaylist/render/DisplayListRenderer.h"
#include "layers/displaylist/render/tile/DrawTask.h"
#include "layers/displaylist/render/tile/TileFrameBudget.h"

namespace tgfx {
TileCaptureScheduler::TileCaptureScheduler(const DisplayListRenderParams& renderParams,
                                           Surface* surface, const std::vector<DrawTask>& tileTasks,
                                           bool hasBackgroundStyle, bool budgetEnabled)
    : renderParams(renderParams), surface(surface), tileTasks(tileTasks),
      hasBackgroundStyle(hasBackgroundStyle) {
  if (hasBackgroundStyle) {
    scaleCaptures = CaptureTasksByScale(renderParams, surface, tileTasks, budgetEnabled);
  }
}

TileCaptureScheduler::~TileCaptureScheduler() = default;

CrossPassCache* TileCaptureScheduler::resolveCapture(
    const DrawTask& task, size_t orderIndex, const std::vector<size_t>& order,
    const TileFrameBudget& budget, const std::vector<BackgroundFootprint>& frameFootprints) {
  auto rasterScale = task.rasterScale();
  if (task.optional() && budget.enabled()) {
    if (!hasBackgroundStyle || FloatNearlyZero(rasterScale)) {
      return nullptr;
    }
    // Capture only after the budget admits the first task of a run. Consecutive optional tasks of
    // one scale share one capture, adding tiles while the union's estimated capture cost fits the
    // remaining budget so a tight budget does not pay for dropped tiles.
    const bool reusable = optionalGroup.capture != nullptr &&
                          optionalGroup.rasterScale == rasterScale &&
                          orderIndex < optionalGroup.endIndex;
    if (!reusable) {
      size_t groupEnd = orderIndex;
      optionalGroup.capture =
          CaptureOptionalTaskGroup(renderParams, surface, tileTasks, order, orderIndex, rasterScale,
                                   budget, frameFootprints, &groupEnd);
      optionalGroup.rasterScale = rasterScale;
      optionalGroup.endIndex = groupEnd;
    }
    return optionalGroup.capture.get();
  }
  return findScaleCapture(rasterScale);
}

CrossPassCache* TileCaptureScheduler::findScaleCapture(float rasterScale) const {
  for (auto& scaleCapture : scaleCaptures) {
    if (scaleCapture.first == rasterScale) {
      return scaleCapture.second.get();
    }
  }
  return nullptr;
}

std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>>
TileCaptureScheduler::CaptureTasksByScale(const DisplayListRenderParams& renderParams,
                                          Surface* surface, const std::vector<DrawTask>& tileTasks,
                                          bool skipOptional) {
  std::vector<std::pair<float, std::vector<size_t>>> groups = {};
  for (size_t i = 0; i < tileTasks.size(); ++i) {
    if (skipOptional && tileTasks[i].optional()) {
      continue;
    }
    auto found = false;
    for (auto& group : groups) {
      if (group.first == tileTasks[i].rasterScale()) {
        group.second.push_back(i);
        found = true;
        break;
      }
    }
    if (!found) {
      groups.push_back({tileTasks[i].rasterScale(), {i}});
    }
  }
  std::vector<std::pair<float, std::unique_ptr<CrossPassCache>>> captures = {};
  captures.reserve(groups.size());
  for (auto& group : groups) {
    auto cache =
        BackgroundHelper::CaptureTasks(renderParams, surface, tileTasks, group.second, group.first);
    captures.push_back({group.first, std::move(cache)});
  }
  return captures;
}

std::unique_ptr<CrossPassCache> TileCaptureScheduler::CaptureOptionalTaskGroup(
    const DisplayListRenderParams& renderParams, Surface* surface,
    const std::vector<DrawTask>& tileTasks, const std::vector<size_t>& order, size_t orderIndex,
    float rasterScale, const TileFrameBudget& budget,
    const std::vector<BackgroundFootprint>& frameFootprints, size_t* groupEndOut) {
  auto groupIndices = std::vector<size_t>{order[orderIndex]};
  auto groupEnd = orderIndex + 1;
  auto groupRect = tileTasks[order[orderIndex]].tileRect();
  auto groupViewMatrix = Matrix::MakeScale(rasterScale);
  auto inverseViewMatrix = Matrix::I();
  auto canEstimate = groupViewMatrix.invert(&inverseViewMatrix);
  const auto budgetLeftUs = budget.remainingUs();
  while (groupEnd < order.size()) {
    auto nextIndex = order[groupEnd];
    const auto& nextTask = tileTasks[nextIndex];
    if (!nextTask.optional() || nextTask.rasterScale() != rasterScale) {
      break;
    }
    auto candidateRect = groupRect;
    candidateRect.join(nextTask.tileRect());
    auto estimateUs = 0.0;
    if (canEstimate) {
      estimateUs = budget.captureCostUs(BackgroundHelper::FootprintCountForRect(
          candidateRect, inverseViewMatrix, rasterScale, frameFootprints));
    }
    if (estimateUs > budgetLeftUs) {
      break;
    }
    groupRect = candidateRect;
    groupIndices.push_back(nextIndex);
    ++groupEnd;
  }
  *groupEndOut = groupEnd;
  return BackgroundHelper::CaptureTasks(renderParams, surface, tileTasks, groupIndices,
                                        rasterScale);
}

}  // namespace tgfx
