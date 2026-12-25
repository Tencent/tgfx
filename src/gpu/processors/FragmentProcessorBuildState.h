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
//  license is distributed on an "AS IS" basis, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include "gpu/processors/FragmentProcessor.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class Context;
class Image;

/**
 * Identifies one image build within a pass and keeps its inputs alive across retries.
 */
struct ImageBuildInvocation {
  std::shared_ptr<Image> image = nullptr;
  Rect drawRect = {};
  std::optional<Matrix> uvMatrix = std::nullopt;
  SamplingArgs samplingArgs = {};
  float drawScale = 1.0f;

  bool operator==(const ImageBuildInvocation& other) const;
};

/**
 * Shares materialized images across every offscreen pass created by one draw. Each pass owns its
 * own sampler budget, but reusing these bakes prevents nested passes from re-baking the same
 * window until the draw stalls. The caller keeps this state on the stack while building fragment
 * processors; it never outlives the draw or carries layer/tile state.
 */
class FragmentProcessorMaterializationState {
 public:
  // Returns the bake recorded for this image, window, draw scale, and render flags.
  std::shared_ptr<Image> findMaterialized(const std::shared_ptr<Image>& image, const Rect& window,
                                          float drawScale, uint32_t renderFlags) const;

  void addMaterialized(const std::shared_ptr<Image>& image, const Rect& window, float drawScale,
                       uint32_t renderFlags, std::shared_ptr<Image> materialized);

 private:
  struct MaterializedEntry {
    std::shared_ptr<Image> image = nullptr;
    Rect window = {};
    float drawScale = 1.0f;
    uint32_t renderFlags = 0;
    std::shared_ptr<Image> materialized = nullptr;
  };

  std::vector<MaterializedEntry> materializedEntries = {};
};

/**
 * Tracks the fragment sampler budget for one draw or offscreen pass. The caller seeds fixed
 * sampler usage before recursive FragmentProcessor::Make() calls open frames. Overflow is
 * resolved by materializing an image boundary or propagated to an enclosing boundary; it never
 * leaves an invalid program behind.
 */
class FragmentProcessorBuildState {
 public:
  /**
   * Keeps candidates from temporary images inside this boundary so an enclosing retry
   * materializes the stable outer image instead.
   */
  class MaterializationBoundary {
   public:
    explicit MaterializationBoundary(FragmentProcessorBuildState* state) : state(state) {
      if (state != nullptr) {
        ++state->materializationBoundaryDepth;
      }
    }

    ~MaterializationBoundary() {
      if (state != nullptr) {
        --state->materializationBoundaryDepth;
      }
    }

    MaterializationBoundary(const MaterializationBoundary&) = delete;
    MaterializationBoundary& operator=(const MaterializationBoundary&) = delete;

   private:
    FragmentProcessorBuildState* state = nullptr;
  };

  explicit FragmentProcessorBuildState(Context* context, size_t fixedSamplers = 0);

  // Creates a state with a caller-supplied limit; zero disables enforcement (used in tests).
  FragmentProcessorBuildState(Context* context, size_t fixedSamplers, size_t samplerLimit);

  bool failed() const {
    return exceeded;
  }

  /**
   * Rebuilds a processor group until its combined sampler count fits. Only images using more than
   * one binding can be selected; the caller publishes processors only after a successful build.
   */
  template <typename Build>
  bool buildGroup(Build&& build) {
    if (exceeded) {
      return false;
    }
    while (true) {
      frames.push_back({usedSamplers, materializationBoundaryDepth, {}});
      auto count = build();
      auto result = finishGroup(count);
      if (result != Result::Retry) {
        return result == Result::Success;
      }
    }
  }

  template <typename Build>
  PlacementPtr<FragmentProcessor> buildProcessor(Build&& build) {
    PlacementPtr<FragmentProcessor> processor;
    if (!buildGroup([&]() -> std::optional<size_t> {
          processor = build();
          if (!processor) {
            return std::nullopt;
          }
          return processor->estimatedTotalTextureSamplers();
        })) {
      return nullptr;
    }
    return processor;
  }

 private:
  struct ImageCost {
    ImageBuildInvocation image;
    size_t samplers;
  };

  struct Frame {
    size_t initialSamplers;
    size_t boundaryDepth;
    std::vector<ImageCost> candidates;
  };

  enum class Result { Success, Retry, Failure };
  bool canFit(size_t samplers) const;
  PlacementPtr<FragmentProcessor> commitMaterialized(PlacementPtr<FragmentProcessor> leaf);
  Result finishGroup(std::optional<size_t> count);
  void recordImageCost(const ImageBuildInvocation& image, size_t count);
  size_t imageCost(const ImageBuildInvocation& image) const;
  bool isForced(const ImageBuildInvocation& image) const;
  void addCandidate(const ImageCost& candidate);

  size_t limit = 0;
  size_t usedSamplers = 0;
  size_t materializationBoundaryDepth = 0;
  bool exceeded = false;
  std::vector<Frame> frames;
  std::vector<ImageCost> imageCosts;
  std::vector<ImageBuildInvocation> forcedImages;

  friend class FragmentProcessor;
};
}  // namespace tgfx
