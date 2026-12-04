////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
////////////////////////////////////////////////////////////////////////////////////////////////

#include "WebGPUProgramBuilder.h"
#include <string>
#include "WGSLPrinter.h"
#include "core/utils/Log.h"

namespace tgfx {

std::shared_ptr<Program> WebGPUProgramBuilder::Create(Context* context,
                                                      const ProgramInfo* programInfo) {
  WebGPUProgramBuilder builder(context, programInfo);
  if (!builder.emitAndInstallProcessors()) {
    return nullptr;
  }
  return builder.finalize();
}

WebGPUProgramBuilder::WebGPUProgramBuilder(Context* context, const ProgramInfo* programInfo)
    : ProgramBuilder(context, programInfo), _varyingHandler(this),
      _vertexBuilder(this), _fragBuilder(this) {
}

bool WebGPUProgramBuilder::checkSamplerCounts() {
  auto shaderCaps = context->shaderCaps();
  if (numFragmentSamplers > shaderCaps->maxFragmentSamplers) {
    LOGE("Program would use too many fragment samplers.");
    return false;
  }
  return true;
}

std::shared_ptr<Program> WebGPUProgramBuilder::finalize() {
  return buildTextProgram(WGSLPrinter::Dialect(), WGSLPrinter::PrintStage);
}

}  // namespace tgfx
