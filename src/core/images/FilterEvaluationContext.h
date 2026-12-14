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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <memory>
#include <vector>
#include "tgfx/core/Rect.h"

namespace tgfx {
class TextureProxy;

struct FilterWindowKey {
  const void* producer = nullptr;
  const void* source = nullptr;
  Rect sourceRect = {};
  Rect recordedRect = {};
  int width = 0;
  int height = 0;
  float scaleX = 1.0f;
  float scaleY = 1.0f;

  friend bool operator==(const FilterWindowKey& first, const FilterWindowKey& second) {
    return first.producer == second.producer && first.source == second.source &&
           first.sourceRect == second.sourceRect && first.recordedRect == second.recordedRect &&
           first.width == second.width && first.height == second.height &&
           first.scaleX == second.scaleX && first.scaleY == second.scaleY;
  }
};

/**
 * Holds temporary intermediate textures and the first fatal error for one FilterImage evaluation.
 * The context lives only while a FragmentProcessor graph is built and is never retained by a GPU
 * processor or an Image.
 */
class FilterEvaluationContext {
 public:
  std::shared_ptr<TextureProxy> findTexture(const FilterWindowKey& key) const;

  void addTexture(const FilterWindowKey& key, std::shared_ptr<TextureProxy> texture);

  void reportError(const char* message);

  bool hasError() const {
    return failed;
  }

  int materializationCount() const {
    return static_cast<int>(entries.size());
  }

  const std::vector<Rect>& materializationBounds() const {
    return bounds;
  }

 private:
  struct Entry {
    FilterWindowKey key = {};
    std::shared_ptr<TextureProxy> texture = nullptr;
  };

  std::vector<Entry> entries = {};
  std::vector<Rect> bounds = {};
  bool failed = false;
};

}  // namespace tgfx
