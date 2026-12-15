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

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "gpu/BackingFit.h"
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
  // Raw pointers identify immutable objects that remain alive for the short-lived context.
  const void* producer = nullptr;
  const void* source = nullptr;
  Rect sourceRect = {};
  Rect recordedRect = {};
  int width = 0;
  int height = 0;
  float scale = 1.0f;
  bool mipmapped = false;
  bool alphaOnly = false;
  const ColorSpace* colorSpace = nullptr;
  uint32_t renderFlags = 0;
  FilterMode copyFilterMode = FilterMode::Nearest;
  BackingFit backingFit = BackingFit::Approx;

  bool operator==(const FilterWindowKey& other) const;
  bool operator!=(const FilterWindowKey& other) const {
    return !(*this == other);
  }
};

/**
 * Holds temporary window textures for one fragment processor group. A shared frame image may retain
 * the context until the group's draw ops are built, but GPU processors and persistent caches never
 * own it.
 */
class FilterEvaluationContext {
 public:
  std::shared_ptr<TextureProxy> findTexture(const FilterWindowKey& key) const;

  void addTexture(const FilterWindowKey& key, std::shared_ptr<TextureProxy> texture);

  void reportError(const std::string& message);

  void markFallback() {
    fallbackRequired = true;
  }

  bool hasError() const {
    return failed;
  }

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
  struct Entry {
    FilterWindowKey key = {};
    std::shared_ptr<TextureProxy> texture = nullptr;
  };

  std::vector<Entry> entries = {};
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
