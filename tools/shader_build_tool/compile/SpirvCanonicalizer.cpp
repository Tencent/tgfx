/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "compile/SpirvCanonicalizer.h"
#include <string>
#include <utility>
#include <vector>
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
#include <spirv-tools/optimizer.hpp>
#endif

namespace tgfx {
namespace {

constexpr uint32_t SPIRV_MAGIC_NUMBER = 0x07230203u;

#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
// The pass set every translated catalog module is cleaned up with. Inlining and dead-function
// elimination stay out: the dummy entry calls the operators, and each function has to survive as
// the bundle's unit.
bool OptimizeCatalogModule(std::vector<uint32_t>* spirv, std::string* error) {
  spvtools::Optimizer optimizer(SPV_ENV_UNIVERSAL_1_0);
  std::string diagnostic = {};
  optimizer.SetMessageConsumer(
      [&diagnostic](spv_message_level_t, const char*, const spv_position_t&, const char* message) {
        if (message != nullptr) {
          diagnostic = message;
        }
      });
  optimizer.RegisterPass(spvtools::CreateDeadBranchElimPass())
      .RegisterPass(spvtools::CreateMergeReturnPass())
      .RegisterPass(spvtools::CreateAggressiveDCEPass())
      .RegisterPass(spvtools::CreatePrivateToLocalPass())
      .RegisterPass(spvtools::CreateLocalSingleBlockLoadStoreElimPass())
      .RegisterPass(spvtools::CreateLocalSingleStoreElimPass())
      .RegisterPass(spvtools::CreateScalarReplacementPass())
      .RegisterPass(spvtools::CreateLocalAccessChainConvertPass())
      .RegisterPass(spvtools::CreateLocalMultiStoreElimPass())
      .RegisterPass(spvtools::CreateCCPPass())
      .RegisterPass(spvtools::CreateRedundancyEliminationPass())
      .RegisterPass(spvtools::CreateSimplificationPass())
      .RegisterPass(spvtools::CreateBlockMergePass())
      .RegisterPass(spvtools::CreateAggressiveDCEPass());
  std::vector<uint32_t> optimized = {};
  if (!optimizer.Run(spirv->data(), spirv->size(), &optimized) || optimized.empty()) {
    *error = diagnostic.empty() ? "the module failed to optimize before translation" : diagnostic;
    return false;
  }
  *spirv = std::move(optimized);
  return true;
}
#endif

}  // namespace

bool CheckCatalogModule(const std::vector<uint32_t>& words, std::string* error) {
  if (words.size() <= 5 || words[0] != SPIRV_MAGIC_NUMBER) {
    *error = "the module is too small to hold instructions";
    return false;
  }
  size_t offset = 5;
  while (offset < words.size()) {
    const auto wordCount = words[offset] >> 16;
    if (wordCount == 0 || offset + wordCount > words.size()) {
      *error = "the module's instructions do not parse";
      return false;
    }
    offset += wordCount;
  }
  return true;
}

bool CanonicalizeCatalogModule(std::vector<uint32_t>* spirv, std::string* error) {
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
  if (!OptimizeCatalogModule(spirv, error)) {
    return false;
  }
#else
  // Without a translator nothing reaches a translation, so the module stays as it is.
#endif
  return CheckCatalogModule(*spirv, error);
}

}  // namespace tgfx
