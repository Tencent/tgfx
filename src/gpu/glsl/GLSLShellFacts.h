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

#include <cstdint>
#include <string>
#include <vector>
#include "gpu/ShaderVar.h"

namespace tgfx {

/// Features the GLSL shell enables through extensions.
class PrivateFeature {
 public:
  static constexpr uint32_t OESTexture = 1 << 0;
  static constexpr uint32_t FramebufferFetch = 1 << 1;
};

/// The GLSL-only facts a stage shell prints ahead of its body: the version line, the extensions the
/// program enabled, the precision qualifier and the outputs the stage declares. A language whose
/// shell spells these from its dialect never carries them, so they live beside the GLSL route
/// instead of on a base class every backend inherits.
struct GLSLShellFacts {
  std::string versionDecl = {};
  std::string extensions = {};
  std::string precisionQualifier = {};
  std::vector<ShaderVar> outputs = {};
  uint32_t features = 0;

  /// Appends one `#extension` line the first time its feature bit appears.
  void addFeature(uint32_t featureBit, const std::string& extensionName);

  /// Declares the fragment color output. The destination-color fetch rides the output itself, so
  /// the declaration turns inout exactly when the fetch feature is on and the device does not read
  /// the previous color through a subpass input.
  void declareColorOutput(bool usesSubpassInput);
};

}  // namespace tgfx
