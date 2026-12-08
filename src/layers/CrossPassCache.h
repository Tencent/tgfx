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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <memory>
#include <utility>
#include <vector>
#include "layers/BackgroundSnapshotMap.h"
#include "layers/compositing3d/FragmentSequenceCache.h"

namespace tgfx {

/**
 * Holds state shared by the capture and consume passes of one render. Snapshots and 3D fragment
 * sequences belong to the same raster-scale capture, so a consume pass cannot borrow a sequence
 * clipped by a different scale group. A subtree omitted from capture stores no sequence.
 */
struct CrossPassCache {
  struct ScaleCapture {
    float rasterScale = 0.0f;
    std::unique_ptr<BackgroundSnapshotMap> snapshots = nullptr;
    FragmentSequenceCache fragmentSequences = {};
  };

  std::vector<ScaleCapture> captures = {};

  const ScaleCapture* captureForScale(float rasterScale) const {
    for (const auto& capture : captures) {
      if (capture.rasterScale == rasterScale) {
        return &capture;
      }
    }
    return nullptr;
  }

  ScaleCapture* captureForScale(float rasterScale) {
    for (auto& capture : captures) {
      if (capture.rasterScale == rasterScale) {
        return &capture;
      }
    }
    return nullptr;
  }

  // Returns nullptr when this scale was skipped even if another capture exists.
  BackgroundSnapshotMap* snapshotsForScale(float rasterScale) const {
    const auto* capture = captureForScale(rasterScale);
    return capture != nullptr ? capture->snapshots.get() : nullptr;
  }

  void appendCapture(ScaleCapture capture) {
    captures.push_back(std::move(capture));
  }

  void appendCapture(float rasterScale, std::unique_ptr<BackgroundSnapshotMap> snapshots) {
    ScaleCapture capture = {};
    capture.rasterScale = rasterScale;
    capture.snapshots = std::move(snapshots);
    appendCapture(std::move(capture));
  }
};

}  // namespace tgfx
