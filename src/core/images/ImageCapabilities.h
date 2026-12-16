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

#include <memory>
#include "tgfx/core/BlendMode.h"
#include "tgfx/core/Rect.h"

namespace tgfx {
class FPArgs;
class Image;
class Shader;
class TextureProxy;

/**
 * Internal capability for an image that can materialize a texture for an integer source-aligned
 * window without changing sampling results.
 */
class WindowSamplingSource {
 public:
  virtual ~WindowSamplingSource() = default;

  /**
   * Returns true if sampling a 1:1 source-aligned window texture yields the same pixels as sampling
   * the full image at those source coordinates.
   */
  virtual bool isWindowSamplingInvariant() const = 0;

  /**
   * Locks a texture containing this image at 1:1 source-pixel scale for windowRect. The returned
   * texture origin corresponds to windowRect's top-left corner. Returns nullptr when direct window
   * materialization is unsupported or windowRect is not aligned to integer source pixels inside
   * this image.
   */
  virtual std::shared_ptr<TextureProxy> lockTextureProxyForWindow(const Rect& windowRect,
                                                                  const FPArgs& args) const = 0;
};

/**
 * Describes an image whose pixels are an overlay shader clipped by the source alpha and then
 * blended over that source. Consumers may fuse the overlay into their own sampling shader instead
 * of materializing a separate window texture first.
 */
struct CompositeSource {
  std::shared_ptr<Image> source = nullptr;
  std::shared_ptr<Shader> overlayShader = nullptr;
  BlendMode blendMode = BlendMode::SrcOver;

  bool isValid() const {
    return source != nullptr && overlayShader != nullptr;
  }
};

/**
 * Internal capability for an image that can describe its source-and-overlay composition.
 */
class CompositeSourceProvider {
 public:
  virtual ~CompositeSourceProvider() = default;

  virtual bool getCompositeSource(CompositeSource* source) const = 0;
};

/**
 * Returns the window-sampling capability exposed by image, or nullptr if unsupported. The lookup
 * uses Image::Type so it works when RTTI is disabled.
 */
const WindowSamplingSource* GetWindowSamplingSource(const Image* image);

/**
 * Returns the composite-source capability exposed by image, or nullptr if unsupported.
 */
const CompositeSourceProvider* GetCompositeSourceProvider(const Image* image);
}  // namespace tgfx
