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
 * Unified fragment processor build context for one draw or one standalone pass.
 *
 * A draw shares one context across every offscreen pass it creates so materialized windows can be
 * reused. Each nested pass pushes a fresh sampler budget while sharing the materialization cache,
 * and failures propagate back to the enclosing pass. The caller keeps this state on the stack
 * while constructing processors; it never outlives the draw or carries layer/tile/cross-draw
 * state.
 */
class FragmentProcessorBuildState {
 private:
  class PassScope {
   public:
    PassScope() = default;
    explicit PassScope(FragmentProcessorBuildState* state, size_t fixedSamplers = 0);
    ~PassScope();

    PassScope(const PassScope&) = delete;
    PassScope& operator=(const PassScope&) = delete;
    PassScope(PassScope&& other) noexcept;
    PassScope& operator=(PassScope&& other) noexcept;

   private:
    void release();
    FragmentProcessorBuildState* state = nullptr;
  };

 public:
  /**
   * Owns a fresh sampler budget for an offscreen pass. With a parent context, the pass shares its
   * materialization cache and propagates failures back to the parent; otherwise a standalone
   * context is created.
   */
  class PassContext;

  explicit FragmentProcessorBuildState(Context* context, size_t fixedSamplers = 0);
  FragmentProcessorBuildState(Context* context, size_t fixedSamplers, size_t samplerLimit);

  bool failed() const {
    return !passes.empty() && passes.back().exceeded;
  }

  /**
   * Rebuilds a processor group until its combined sampler count fits. Materialization candidates
   * are tried from highest to lowest sampler cost; failed candidates are excluded and the next
   * candidate is attempted. Candidates are exposed to an enclosing group only on success.
   */
  template <typename Build>
  bool buildGroup(Build&& build) {
    if (passes.empty() || passes.back().exceeded) {
      return false;
    }
    const auto passIndex = passes.size() - 1;
    std::vector<ImageCost> candidates;
    while (true) {
      passes[passIndex].exceeded = false;
      passes[passIndex].forcedFailure = false;
      passes[passIndex].frames.push_back(
          {passes[passIndex].usedSamplers, passes[passIndex].transientDepth, {}});
      auto count = build();
      auto frame = std::move(passes[passIndex].frames.back());
      passes[passIndex].frames.pop_back();
      passes[passIndex].usedSamplers = frame.initialSamplers;
      for (const auto& candidate : frame.candidates) {
        mergeCandidate(candidates, candidate);
      }
      if (!passes[passIndex].exceeded && !passes[passIndex].forcedFailure && count.has_value() &&
          canFit(*count)) {
        passes[passIndex].usedSamplers += *count;
        for (const auto& candidate : candidates) {
          addCandidate(candidate);
        }
        return true;
      }
      if (!count.has_value() && !passes[passIndex].exceeded && !passes[passIndex].forcedFailure) {
        return false;
      }
      passes[passIndex].forcedFailure = false;
      const ImageCost* best = nullptr;
      for (const auto& candidate : candidates) {
        if (!isForced(candidate.image) && !isRejected(candidate.image) &&
            (!best || candidate.samplers > best->samplers)) {
          best = &candidate;
        }
      }
      if (best == nullptr) {
        passes[passIndex].exceeded = true;
        return false;
      }
      passes[passIndex].forcedImages.push_back(best->image);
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
  friend class FragmentProcessor;

  struct ImageCost {
    ImageBuildInvocation image;
    size_t samplers = 0;
  };

  struct Frame {
    size_t initialSamplers = 0;
    size_t boundaryDepth = 0;
    std::vector<ImageCost> candidates;
  };

  struct PassState {
    size_t limit = 0;
    size_t usedSamplers = 0;
    bool exceeded = false;
    bool forcedFailure = false;
    size_t transientDepth = 0;
    std::vector<Frame> frames;
    std::vector<ImageCost> imageCosts;
    std::vector<ImageBuildInvocation> forcedImages;
    std::vector<ImageBuildInvocation> rejectedImages;
  };

  struct MaterializedEntry {
    std::shared_ptr<Image> image = nullptr;
    Rect window = {};
    float drawScale = 1.0f;
    uint32_t renderFlags = 0;
    std::shared_ptr<Image> materialized = nullptr;
  };

  class TransientScope {
   public:
    explicit TransientScope(FragmentProcessorBuildState* state);
    ~TransientScope();

    TransientScope(const TransientScope&) = delete;
    TransientScope& operator=(const TransientScope&) = delete;
    TransientScope(TransientScope&& other) noexcept;
    TransientScope& operator=(TransientScope&& other) noexcept;

   private:
    void release();
    FragmentProcessorBuildState* state = nullptr;
    size_t passIndex = 0;
  };

  void pushPass(size_t fixedSamplers, size_t limit);
  void popPass();
  bool canFit(size_t samplers) const;
  void clearFailure();
  PlacementPtr<FragmentProcessor> commitMaterialized(PlacementPtr<FragmentProcessor> leaf);
  void recordImageCost(const ImageBuildInvocation& image, size_t count);
  size_t imageCost(const ImageBuildInvocation& image) const;
  bool isForced(const ImageBuildInvocation& image) const;
  bool isRejected(const ImageBuildInvocation& image) const;
  void rejectForced(const ImageBuildInvocation& image);
  void addCandidate(const ImageCost& candidate);
  static void mergeCandidate(std::vector<ImageCost>& candidates, const ImageCost& candidate);
  std::shared_ptr<Image> findMaterialized(const std::shared_ptr<Image>& image, const Rect& window,
                                          float drawScale, uint32_t renderFlags) const;
  void addMaterialized(const std::shared_ptr<Image>& image, const Rect& window, float drawScale,
                       uint32_t renderFlags, std::shared_ptr<Image> materialized);

  size_t deviceLimit = 0;
  std::vector<PassState> passes;
  std::vector<MaterializedEntry> materializedEntries;
};

class FragmentProcessorBuildState::PassContext {
 public:
  PassContext(Context* context, FragmentProcessorBuildState* parentState);

  PassContext(const PassContext&) = delete;
  PassContext& operator=(const PassContext&) = delete;

  FragmentProcessorBuildState* get() const {
    return state;
  }

 private:
  std::optional<FragmentProcessorBuildState> localState;
  PassScope passScope;
  FragmentProcessorBuildState* state = nullptr;
};
}  // namespace tgfx
