/////////////////////////////////////////////////////////////////////////////////////////////////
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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "SPIRVInterfaceLayout.h"
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

bool BuildSPIRVInterfaceLayout(const InterfaceIR& interface, DescriptorLayout& layout,
                               std::string* error) {
  layout = {};
  for (const auto& block : interface.uniformBlocks) {
    if (!layout.addUniform(block.stage, block.binding, error)) {
      return false;
    }
  }
  for (const auto& sampler : interface.samplers) {
    if (!layout.addSampler(sampler.binding, ShaderVisibility::Fragment, error)) {
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
