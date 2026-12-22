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

#include "compile/SpirvOptimizer.h"
#include <string>
#include <vector>
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
#include <spirv-tools/optimizer.hpp>
#endif

namespace tgfx {

#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
namespace {

/// Keeps the last message spirv-opt reports, so a failed run names its reason. A functor rather
/// than a lambda: the project avoids lambdas.
struct DiagnosticKeeper {
  std::string* diagnostic = nullptr;

  void operator()(spv_message_level_t, const char*, const spv_position_t&,
                  const char* message) const {
    if (message != nullptr) {
      *diagnostic = message;
    }
  }
};

}  // namespace
#endif

bool OptimizeSpirvModule(const std::vector<uint32_t>& words, SpirvPassSet passes,
                         std::vector<uint32_t>* optimized, std::string* error) {
#ifdef TGFX_SHADER_TOOL_HAS_TRANSLATOR
  // An exported library module carries OpCapability Linkage, which a Vulkan target environment
  // refuses. The runtime links the module without validating it and the driver refuses an invalid
  // one when the pipeline is created, so the module is optimized as universal SPIR-V here.
  spvtools::Optimizer optimizer(SPV_ENV_UNIVERSAL_1_0);
  std::string diagnostic = {};
  optimizer.SetMessageConsumer(DiagnosticKeeper{&diagnostic});
  if (passes == SpirvPassSet::Translation) {
    // Inlining and dead-function elimination stay out: the dummy entry calls the operators, and
    // each function has to survive as the bundle's unit.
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
  } else {
    optimizer.RegisterPerformancePasses();
  }
  if (!optimizer.Run(words.data(), words.size(), optimized) || optimized->empty()) {
    *error = diagnostic.empty() ? "the module failed to optimize" : diagnostic;
    return false;
  }
  return true;
#else
  (void)passes;
  (void)error;
  *optimized = words;
  return true;
#endif
}

}  // namespace tgfx
