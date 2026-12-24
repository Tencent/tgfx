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
#include "gpu/SamplingArgs.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class Context;
class FragmentProcessor;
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
        savedCandidate = state->pendingMaterializationCandidate;
        state->pendingMaterializationCandidate.reset();
        ++state->materializationBoundaryDepth;
      }
    }

    ~MaterializationBoundary() {
      if (state != nullptr) {
        --state->materializationBoundaryDepth;
        state->pendingMaterializationCandidate = std::move(savedCandidate);
      }
    }

    MaterializationBoundary(const MaterializationBoundary&) = delete;
    MaterializationBoundary& operator=(const MaterializationBoundary&) = delete;

   private:
    FragmentProcessorBuildState* state = nullptr;
    std::optional<ImageBuildInvocation> savedCandidate = std::nullopt;
  };

  explicit FragmentProcessorBuildState(Context* context, size_t fixedSamplers = 0);

  /**
   * Creates a state with an explicit sampler limit. A limit of zero disables enforcement. This is
   * used by callers that already own the pass budget, including tests that simulate device limits.
   */
  FragmentProcessorBuildState(Context* context, size_t fixedSamplers, size_t samplerLimit);

  size_t samplerLimit() const {
    return limit;
  }

  size_t usedSamplers() const {
    return liveSamplers;
  }

  bool hasSamplerLimit() const {
    return limit > 0;
  }

  bool failed() const {
    return failure;
  }

  bool overflowed() const {
    return overflow;
  }

  bool hasActiveFrame() const {
    return !frames.empty();
  }

  void markFailed() {
    failure = true;
  }

  void markOverflow() {
    overflow = true;
  }

  void clearOverflow() {
    overflow = false;
  }

  bool addFixedSamplers(size_t count);

  bool canCommitLeaf(size_t samplers) const;

  /**
   * Charges a processor that was constructed outside this state's Make() frames. This must only be
   * called when no frame is active.
   */
  bool chargeStandalone(const FragmentProcessor* processor);

  void pushFrame();

  /**
   * Commits the current frame. If the included samplers would exceed the limit, the frame's child
   * contribution is rolled back, the frame is popped, and false is returned.
   */
  bool finishFrame(size_t totalSamplers);

  /**
   * Drops the current frame and removes its child contribution without committing a processor.
   */
  void cancelFrame();

  /**
   * Adds a materialized texture processor to the current parent frame (if any) or to the completed
   * top-level total. Returns false when the leaf itself cannot fit in the remaining budget.
   */
  bool commitLeaf(size_t samplers);

  void recordImageSamplerCost(const ImageBuildInvocation& image, size_t samplers);

  /**
   * Returns the sampler cost observed for an image build invocation in this pass, or zero when
   * that invocation has not completed yet. An invocation whose cost is one cannot reduce the pass
   * sampler count by materializing, so it is not selected as a truncation boundary.
   */
  size_t imageSamplerCost(const ImageBuildInvocation& image) const;

  /**
   * Records the image invocation that could not be built with the remaining sampler budget. A
   * parent image can force this inner boundary to materialize and retry its own construction
   * instead of materializing the entire parent subtree. Invocations inside a
   * MaterializationBoundary are ignored.
   */
  void recordMaterializationCandidate(const ImageBuildInvocation& image) {
    if (!frames.empty() &&
        frames.back().materializationBoundaryDepth < materializationBoundaryDepth) {
      return;
    }
    pendingMaterializationCandidate = image;
  }

  /**
   * Returns the pending candidate when it differs from the current image and has not already been
   * forced. The caller is responsible for calling forceMaterialize() and retrying construction.
   */
  std::optional<ImageBuildInvocation> takeMaterializationCandidate(
      const ImageBuildInvocation* currentImage) const {
    if (!pendingMaterializationCandidate.has_value() ||
        (currentImage != nullptr && *pendingMaterializationCandidate == *currentImage) ||
        shouldForceMaterialize(*pendingMaterializationCandidate)) {
      return std::nullopt;
    }
    return pendingMaterializationCandidate;
  }

  void forceMaterialize(const ImageBuildInvocation& image) {
    if (!shouldForceMaterialize(image)) {
      forcedImages.push_back(image);
    }
  }

  bool shouldForceMaterialize(const ImageBuildInvocation& image) const {
    for (const auto& forced : forcedImages) {
      if (forced == image) {
        return true;
      }
    }
    return false;
  }

  void clearMaterializationCandidate() {
    pendingMaterializationCandidate.reset();
  }

  /**
   * Adds a successfully built multi-sampler image invocation to the current frame so an enclosing
   * shader can choose it as a materialization boundary.
   */
  void recordMaterializableImage(const ImageBuildInvocation& image);

  std::vector<ImageBuildInvocation> currentFrameMaterializableImages() const;

 private:
  struct Frame {
    size_t childSamplers = 0;
    std::vector<ImageBuildInvocation> materializableImages = {};
    size_t materializationBoundaryDepth = 0;
  };

  struct ImageSamplerCost {
    ImageBuildInvocation image = {};
    size_t samplers = 0;
  };

  size_t limit = 0;
  size_t liveSamplers = 0;
  size_t materializationBoundaryDepth = 0;
  bool failure = false;
  bool overflow = false;
  std::vector<Frame> frames = {};
  std::vector<ImageSamplerCost> imageSamplerCosts = {};
  std::optional<ImageBuildInvocation> pendingMaterializationCandidate = std::nullopt;
  std::vector<ImageBuildInvocation> forcedImages = {};
};
}  // namespace tgfx
