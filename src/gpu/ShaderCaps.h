/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#pragma once

#include <cstdint>
#include <string>
#include "tgfx/gpu/GPU.h"

namespace tgfx {
/**
 * ShaderCaps describes the capabilities of the shader language.
 */
class ShaderCaps {
 public:
  /**
   * Creates a new ShaderCaps instance based on the provided GPU backend.
   */
  ShaderCaps() = default;
  explicit ShaderCaps(GPU* gpu);

  /**
   * Indicates if the shader language requires precision modifiers (lowp, mediump, highp) to be
   * explicitly specified for floating point types.
   */
  bool usesPrecisionModifiers = false;

  /**
   * The default float precision declaration an ES-class device needs ahead of a shader body, or an
   * empty string on a language that carries no precision modifiers. The generated stages and the
   * hand-written test shaders both read it from here, so the two cannot drift apart.
   */
  const char* precisionQualifier() const {
    return usesPrecisionModifiers ? "precision mediump float;" : "";
  }

  /**
   * The version declaration the shader language requires at the top of every shader source.
   */
  std::string versionDeclString;

  /**
   * Indicates if the shader language supports framebuffer fetch, which allows reading the current
   * contents of the framebuffer in the fragment shader.
   */
  bool frameBufferFetchSupport = false;

  /**
   * The extension string required to enable framebuffer fetch support, if any.
   */
  std::string frameBufferFetchExtensionString;

  /**
   * The builtin expression the framebuffer fetch reads when the extension cannot read the fragment
   * output variable itself. Empty when the output variable is declared inout and carries the read.
   */
  std::string frameBufferFetchInputName;

  /**
   * Whether the framebuffer fetch reads through a subpass input instead of a color attachment.
   */
  bool frameBufferFetchUsesSubpassInput = false;

  /**
   * Returns the maximum number of texture samplers that can be used in a shader.
   */
  int maxFragmentSamplers = 0;

  /// Exclusive bound on user varying locations, or zero if the backend does not report one.
  uint32_t maxInterStageLocations = 0;

  /**
   * Returns the maximum size in bytes of a uniform buffer object (UBO) supported by the
   * shader language.
   */
  int64_t maxUBOSize = 0;

  /**
   * Returns the required alignment in bytes for offsets within a uniform buffer object (UBO).
   */
  int uboOffsetAlignment = 1;

  /**
   * Whether operations that depend on implicit derivatives must be emitted in uniform
   * control flow. Vulkan and WebGPU enable this for both IR construction and validation.
   */
  bool requiresUniformControlFlow = false;
};
}  // namespace tgfx
