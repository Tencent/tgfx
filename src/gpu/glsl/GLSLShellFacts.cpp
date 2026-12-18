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

#include "gpu/glsl/GLSLShellFacts.h"
#include "gpu/ShaderBindingContract.h"

namespace tgfx {

void GLSLShellFacts::addFeature(uint32_t featureBit, const std::string& extensionName) {
  if ((featureBit & features) != 0) {
    return;
  }
  extensions += "#extension " + extensionName + ": require\n";
  features |= featureBit;
}

void GLSLShellFacts::declareColorOutput(bool usesSubpassInput) {
  // The FramebufferFetch bit is set exactly when the IR reads the destination color and the
  // device's GL extension fetches through the output variable, so the inout declaration and the
  // extension the feature carries are emitted for the same programs.
  const auto modifier = (features & PrivateFeature::FramebufferFetch) != 0 && !usesSubpassInput
                            ? ShaderVar::TypeModifier::InOut
                            : ShaderVar::TypeModifier::Out;
  outputs.emplace_back(CUSTOM_COLOR_OUTPUT_NAME, SLType::Float4, modifier);
}

}  // namespace tgfx
