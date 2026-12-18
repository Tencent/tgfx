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

#include "cli/emit/SpirvSection.h"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "cli/pipeline/CatalogPipeline.h"
#include "compile/GlslTypeTable.h"
#include "compile/SpirvExport.h"
#include "compile/SpirvOptimizer.h"
#include "compile/SpirvSplitter.h"

namespace tgfx {

bool AppendSpirvSection(const std::vector<CatalogEntry>& entries, CatalogPipeline* pipeline,
                        const std::vector<OperatorSignature>& signatures, LibrarySection* section,
                        std::string* error) {
  // The section links against the one module the text sections translate, so the catalog is
  // assembled, compiled and canonicalized once per run however many sections ask for it.
  const std::vector<uint32_t>* canonical = nullptr;
  std::string moduleError = {};
  if (!pipeline->canonicalModule(entries, "", &canonical, &moduleError)) {
    *error = "SPIR-V section: " + moduleError;
    return false;
  }
  for (const auto& signature : signatures) {
    // An operator with no dependency has no module to export: its body is a closed expression the
    // text printers inline, and no program ever links it. Skipping it here is the contract, not a
    // gap; only an operator that declares modules and loses one is a build error.
    if (signature.includes.empty()) {
      continue;
    }
    std::vector<OperatorModuleParam> params = {};
    bool unsupported = false;
    for (const auto& param : signature.params) {
      // A fixed-size array parameter has no ABI class the reflection can compare, so the offline
      // build refuses it. The operator stays available to the text routes; a Vulkan program that
      // calls it fails while lowering the call, with the operator named.
      if (param.arrayCount > 0) {
        unsupported = true;
        break;
      }
      const auto type = SLTypeFromName(param.type);
      if (type == SLType::Void) {
        *error = "SPIR-V section: '" + signature.functionName + "' has the parameter '" +
                 param.name + "' of type '" + param.type + "', which has no SLType";
        return false;
      }
      // An external or rectangle sampler exists on OpenGL alone: it has no SPIR-V type Vulkan
      // accepts, so a Vulkan program can never call an operator that takes one and the module has
      // nothing to compile.
      if (type == SLType::TextureExternalSampler || type == SLType::Texture2DRectSampler) {
        unsupported = true;
        break;
      }
      params.push_back({type, false, 0});
    }
    if (unsupported) {
      continue;
    }
    const auto returnType = SLTypeFromName(signature.returnType);
    if (returnType == SLType::Void) {
      *error = "SPIR-V section: '" + signature.functionName + "' returns '" + signature.returnType +
               "', which has no SLType";
      return false;
    }

    std::string sliceError = {};
    auto words = SliceSpirvFunction(*canonical, signature.functionName.c_str(), &sliceError);
    if (words.empty()) {
      *error = "SPIR-V section: '" + signature.functionName + "' cannot be sliced: " + sliceError;
      return false;
    }
    // The slice still calls its helpers: the performance passes inline them and drop what nothing
    // reaches, which leaves the one exported function the runtime linker reads.
    std::string optimizeError = {};
    std::vector<uint32_t> optimized = {};
    if (!OptimizeSpirvModule(words, SpirvPassSet::Performance, &optimized, &optimizeError)) {
      *error =
          "SPIR-V section: '" + signature.functionName + "' did not optimize: " + optimizeError;
      return false;
    }
    words = std::move(optimized);
    std::string checkError = {};
    if (!CheckLinkableModule(words, &checkError)) {
      *error = "SPIR-V section: '" + signature.functionName + "' is not linkable: " + checkError;
      return false;
    }
    // The module is linked at runtime against the manifest's parameter table, so the compiled
    // function type and that table must agree before the module enters the bundle. The GLSL sources
    // alone cannot prove this: implicit conversions let a mis-parsed parameter compile while the
    // callee keeps its real type.
    std::string reflectError = {};
    const auto reflected =
        ReflectFunctionSignature(words, signature.functionName.c_str(), &reflectError);
    if (!reflectError.empty()) {
      *error = "SPIR-V section: cannot reflect '" + signature.functionName + "': " + reflectError;
      return false;
    }
    if (!MatchesDeclaredAbi(params, reflected)) {
      *error = "SPIR-V section: '" + signature.functionName +
               "' compiles to a different ABI than the manifest declares (module: " +
               DescribeAbi(reflected) + "; manifest: " + DescribeAbi(params) + ")";
      return false;
    }
    if (words.size() > UINT32_MAX / sizeof(uint32_t)) {
      *error = "SPIR-V section: '" + signature.functionName +
               "' is larger than the bundle format's 32-bit source size";
      return false;
    }
    const size_t moduleSize = words.size() * sizeof(uint32_t);
    const size_t nameEnd = section->pool.size() + signature.functionName.size() + 1;
    const size_t padding = (sizeof(uint32_t) - nameEnd % sizeof(uint32_t)) % sizeof(uint32_t);
    const size_t appended = signature.functionName.size() + 1 + padding + moduleSize + 1;
    if (section->entries.size() >= UINT32_MAX || section->pool.size() > UINT32_MAX ||
        appended > UINT32_MAX - section->pool.size()) {
      *error = "SPIR-V section: '" + signature.functionName +
               "' does not fit the bundle format's 32-bit offsets";
      return false;
    }
    LibrarySectionEntry entry = {};
    entry.name = static_cast<uint32_t>(section->pool.size());
    section->pool += signature.functionName;
    section->pool.push_back('\0');
    section->pool.append(padding, '\0');
    entry.source = static_cast<uint32_t>(section->pool.size());
    entry.sourceSize = static_cast<uint32_t>(moduleSize);
    const auto* bytes = reinterpret_cast<const char*>(words.data());
    section->pool.append(bytes, moduleSize);
    entry.requires = static_cast<uint32_t>(section->pool.size());
    section->pool.push_back('\0');
    section->entries.push_back(entry);
  }
  return true;
}

}  // namespace tgfx
