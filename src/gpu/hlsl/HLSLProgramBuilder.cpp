////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
////////////////////////////////////////////////////////////////////////////////////////////////

#include "HLSLProgramBuilder.h"
#include <string>
#include "core/utils/Log.h"
#include "gpu/hlsl/HLSLPrinter.h"

// <windows.h> (pulled in by the D3D12 headers this backend compiles against) defines `interface`
// as a macro expanding to `struct`, while InterfaceIR's member carries that name.
#ifdef interface
#undef interface
#endif

namespace tgfx {

std::shared_ptr<Program> HLSLProgramBuilder::Create(Context* context,
                                                    const ProgramInfo* programInfo) {
  HLSLProgramBuilder builder(context, programInfo);
  if (!builder.emitAndInstallProcessors()) {
    return nullptr;
  }
  return builder.finalize();
}

HLSLProgramBuilder::HLSLProgramBuilder(Context* context, const ProgramInfo* programInfo)
    : ProgramBuilder(context, programInfo), _varyingHandler(this),
      _vertexBuilder(this), _fragBuilder(this) {
}

bool HLSLProgramBuilder::checkSamplerCounts() {
  auto shaderCaps = context->shaderCaps();
  if (numFragmentSamplers > shaderCaps->maxFragmentSamplers) {
    LOGE("HLSLProgramBuilder: the program would use too many fragment samplers.");
    return false;
  }
  return true;
}

std::shared_ptr<Program> HLSLProgramBuilder::finalize() {
  return buildTextProgram(HLSLPrinter::Dialect(), HLSLPrinter::PrintStage);
}

}  // namespace tgfx
