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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <any>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "gpu/BackingFit.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"
#include "tgfx/gpu/FilterMode.h"

namespace tgfx {
class ColorSpace;
class Image;
class TextureProxy;
class TPArgs;

/**
 * Identifies a finite filter output window that can be shared within one evaluation request or
 * frame-local tile group. producer identifies the immutable filter instance or result image, while
 * the rect and scale describe the exact output grid.
 */
struct FilterWindowKey {
  /**
   * Inputs for constructing a window key. The owner supplies alphaOnly and colorSpace, while
   * source identifies the sampled object and may not be an Image.
   */
  struct Spec {
    const void* producer = nullptr;
    const void* source = nullptr;
    const Image* owner = nullptr;
    Rect sourceRect = {};
    Rect recordedRect = {};
    int width = 0;
    int height = 0;
    float scale = 1.0f;
    bool mipmapped = false;
    uint32_t renderFlags = 0;
    FilterMode copyFilterMode = FilterMode::Nearest;
    BackingFit backingFit = BackingFit::Approx;
  };

  static FilterWindowKey Make(const Spec& spec);

  // producer identifies the immutable filter or image instance that owns the cached window.
  const void* producer = nullptr;
  // source identifies the image sampled by the producer.
  const void* source = nullptr;
  // sourceRect is the full allocated grid range in source-image coordinates.
  Rect sourceRect = {};
  // recordedRect is the subset of sourceRect backed by real source pixels.
  Rect recordedRect = {};
  // width and height are the allocated texture dimensions.
  int width = 0;
  int height = 0;
  // scale maps source-image coordinates to the allocated texture.
  float scale = 1.0f;
  bool mipmapped = false;
  bool alphaOnly = false;
  const ColorSpace* colorSpace = nullptr;
  uint32_t renderFlags = 0;
  // copyFilterMode can change resampled pixels and must participate in the key.
  FilterMode copyFilterMode = FilterMode::Nearest;
  // backingFit changes texture padding and must participate in the key.
  BackingFit backingFit = BackingFit::Approx;

  bool operator==(const FilterWindowKey& other) const;
  bool operator!=(const FilterWindowKey& other) const {
    return !(*this == other);
  }
};

/**
 * Identifies a transient filter planning result within one request. The rect, matrix, scale, and
 * backend limit are all inputs that can change the resulting source window.
 */
struct FilterWindowCacheKey {
  const void* producer = nullptr;
  const void* source = nullptr;
  Rect rect = {};
  Matrix matrix = Matrix::I();
  float scale = 1.0f;
  int maximumTextureDimension = 0;

  bool operator==(const FilterWindowCacheKey& other) const;
  bool operator!=(const FilterWindowCacheKey& other) const {
    return !(*this == other);
  }
};

/**
 * Holds temporary window textures and planning results for one fragment processor group. The
 * context is valid only while the group's fragment processor graphs are being built; built
 * processors retain the texture proxies they sample, while persistent GPU caches never own it.
 */
class FilterEvaluationContext {
 public:
  /**
   * Isolates failures reported while building one draw or one optional fallback attempt. A failed
   * nested attempt can be dismissed after its caller falls back successfully; otherwise the failure
   * propagates to the enclosing scope.
   */
  class Scope {
   public:
    explicit Scope(FilterEvaluationContext* context);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

    bool failed() const;
    void dismiss() {
      dismissed = true;
    }

   private:
    FilterEvaluationContext* context = nullptr;
    bool dismissed = false;
  };

  std::shared_ptr<TextureProxy> findTexture(const FilterWindowKey& key) const;

  void addTexture(const FilterWindowKey& key, std::shared_ptr<TextureProxy> texture);

  const std::any* findWindowPlan(const FilterWindowCacheKey& key) const;

  void addWindowPlan(const FilterWindowCacheKey& key, std::any plan);

  void reportError(const std::string& message);

  void markFallback() {
    fallbackRequired = true;
  }

  bool hasError() const;

  bool shouldFallback() const {
    return fallbackRequired;
  }

  int materializationCount() const {
    return static_cast<int>(entries.size());
  }

  const FilterWindowKey& materializationKey(int index) const {
    return entries[static_cast<size_t>(index)].key;
  }

 private:
  friend class Scope;

  struct Entry {
    FilterWindowKey key = {};
    std::shared_ptr<TextureProxy> texture = nullptr;
  };

  struct PlanEntry {
    FilterWindowCacheKey key = {};
    std::any plan = {};
  };

  std::vector<Entry> entries = {};
  std::vector<PlanEntry> windowPlans = {};
  std::vector<uint8_t> failureScopes = {};
  std::vector<std::string> reportedErrors = {};
  bool failed = false;
  bool fallbackRequired = false;
};

/**
 * Identifies a materialized filter output for sharing within a FilterEvaluationContext.
 */
FilterWindowKey MakeImageFilterWindowKey(const void* producer, const Image* source,
                                         const Rect& renderBounds, const TPArgs& args);

void ReportFilterError(FilterEvaluationContext* context, const std::string& message);

}  // namespace tgfx
