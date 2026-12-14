/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3.0
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tgfx {

/// One module the linker reads: its words borrowed from the caller, never copied.
struct SPIRVModuleView {
  const uint32_t* words = nullptr;
  size_t count = 0;
};

/**
 * Links the frame module with the operator modules it imports into one module.
 *
 * The contract follows the SPIR-V linker for the module shape the operator bundle carries: an
 * imported function is matched to the export of the same symbol and the signatures must agree, the
 * call sites are rewritten to the export, the import declaration and every linkage decoration and
 * capability leave, and capabilities, extensions and extended-instruction imports are the union of
 * what the modules declare. Types and constants are shared between the modules; a declaration that
 * carries a decoration is never shared, and global variables are kept as they are.
 *
 * The modules must stay inside the opcodes the generated layout table accepts, which is the shape
 * the shader build tool checks when it writes the bundle. The result is not validated: the driver
 * refuses an invalid module when the pipeline is created.
 *
 * @param frame     The frame module the shader builder emitted.
 * @param libraries The operator modules the frame imports, in any order.
 * @param out       Receives the linked module.
 * @param error     Receives the failure reason.
 * @return          True on success.
 */
bool LinkSPIRVModules(SPIRVModuleView frame, const std::vector<SPIRVModuleView>& libraries,
                      std::vector<uint32_t>* out, std::string* error);

}  // namespace tgfx
