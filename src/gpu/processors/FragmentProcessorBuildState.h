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
 * Identifies one image build within a pass. The image is retained so materialization candidates
 * and sampler costs remain valid while an enclosing image, such as ProviderImage, retries.
 */
struct ImageBuildInvocation {
  std::shared_ptr<Image> image = nullptr;
  Rect drawRect = {};
  std::optional<Matrix> uvMatrix = std::nullopt;
  SamplingArgs samplingArgs = {};
  float drawScale = 1.0f;

  bool operator==(const ImageBuildInvocation& other) const;

  bool operator!=(const ImageBuildInvocation& other) const {
    return !(*this == other);
  }
};

/**
 * Owns the materialization state that one draw shares with every offscreen pass it creates.
 *
 * Materializing an image bakes it into a texture, and baking is eager: building the leaf
 * processor locks the texture proxy, which renders the source into an offscreen target. That
 * offscreen pass builds its own fragment processors and may materialize again. Each pass owns its
 * own sampler budget, but the baked results belong to the draw: without shared state every pass
 * re-bakes the same images until the draw stalls.
 *
 * The state is owned by the caller and is only used while FragmentProcessors are being
 * constructed. It never outlives the draw and carries no layer, tile, or cross-draw state.
 */
class FragmentProcessorMaterializationState {
 public:
  /**
   * Returns the bake recorded for this image at this window, draw scale, and render flags, or
   * nullptr when the image has not been baked yet.
   */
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
 * Tracks the fragment sampler budget for one draw or one offscreen pass. The state is owned by the
 * caller and is only used while FragmentProcessors are being constructed.
 *
 * For a draw, the caller seeds the state with samplers that are already required by fixed stages
 * (for example a geometry processor or a destination texture). Every recursive
 * FragmentProcessor::Make() call opens a frame. When a frame would exceed the device limit, the
 * caller can materialize the current image into a texture, which replaces that subtree with the
 * samplers of one baked texture. If the current image cannot be materialized, the overflow is
 * propagated to an enclosing image boundary instead of leaving an invalid program behind.
 */
class FragmentProcessorBuildState {
 public:
  /**
   * Prevents materialization candidates produced while an enclosing image evaluates temporary
   * images from escaping to parent frames. Candidates remain usable inside the boundary for local
   * materialization, while the enclosing stable image remains the boundary across retries.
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

  /**
   * Creates a state with an explicit sampler limit. A limit of zero disables enforcement. This is
   * used by callers that already own the pass budget, including tests that simulate device limits.
   */
  FragmentProcessorBuildState(Context* context, size_t fixedSamplers, size_t samplerLimit);

  bool failed() const {
    return exceeded;
  }

  /**
   * Builds processors that will share a program. The callback returns their combined sampler count,
   * or nullopt if construction failed. A retry rebuilds the group before its caller publishes any
   * processors. Only an image that previously used more than one binding can be selected.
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
