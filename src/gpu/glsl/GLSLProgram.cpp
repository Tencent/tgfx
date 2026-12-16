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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderCaps.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

std::shared_ptr<Program> ProgramBuilder::finalizeGLSLText() {
  // The destination-color fetch rides the fragment output itself: when the IR reads it and the
  // device's GL extension supports fetching through the output variable, declaring the output
  // inout (declareCustomOutputColor) and the extension together makes the read return the
  // previous fragment's color. Without the extension the dst copy covers the read instead.
  auto shaderCaps = getContext()->shaderCaps();
  if (StageHasNode(programIRBuilder().IR().fragment, IRNodeKind::ReadDestinationColor) &&
      shaderCaps->frameBufferFetchSupport && !shaderCaps->frameBufferFetchUsesSubpassInput &&
      !shaderCaps->frameBufferFetchExtensionString.empty()) {
    glslFactsOf(ShaderStage::Fragment)
        .addFeature(PrivateFeature::FramebufferFetch, shaderCaps->frameBufferFetchExtensionString);
  }
  return buildTextProgram(GLSLPrinter::Dialect(*shaderCaps), GLSLPrinter::PrintStage);
}

}  // namespace tgfx
