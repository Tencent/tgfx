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

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tgfx {

/// Which passes spirv-opt runs over a module.
enum class SpirvPassSet {
  /// The catalog module's contract: cleanup without inlining or dead-function elimination, because
  /// each function is the unit a translated section distributes.
  Translation,
  /// A library module's full performance set, inlining and dead-function elimination included.
  Performance,
};

/**
 * Optimizes one module with spirv-opt. A build without the translation layer links no optimizer:
 * the module then passes through unchanged, which is what a section that reaches no translator
 * wants.
 * @param words      The module.
 * @param passes     Which pass set runs.
 * @param optimized  Receives the optimized module.
 * @param error      Receives the failure reason.
 * @return           True when the module was optimized, or when no optimizer is linked.
 */
bool OptimizeSpirvModule(const std::vector<uint32_t>& words, SpirvPassSet passes,
                         std::vector<uint32_t>* optimized, std::string* error);

}  // namespace tgfx
