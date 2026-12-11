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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/emit/SpirvSection.h"
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "compile/GlslTypeTable.h"
#include "compile/SPIRVLibrary.h"
#include "core/ShaderSources.h"

namespace tgfx {
namespace {

/// Reads one operator dependency and expands its includes against the shader directory, so the
/// wrapper the SPIR-V module compiles sees the same text a stage build would.
std::string ReadExpandedOperatorSource(const std::string& shaderDir, const std::string& path) {
  std::ifstream file(shaderDir + "/" + path, std::ios::binary);
  if (!file.is_open()) {
    return "";
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  std::string error = {};
  return ExpandStageIncludes(buffer.str(), shaderDir, &error);
}

}  // namespace

bool AppendSpirvSection(const std::string& shaderDir, StageCompiler* compiler,
                        const std::vector<OperatorSignature>& signatures, LibrarySection* section,
                        std::string* error) {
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
      // nothing to compile. The other catalogs drop the same operators through
      // TakesOpenGLOnlySampler.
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
    std::vector<std::string> includeSources = {};
    includeSources.reserve(signature.includes.size());
    for (const auto& include : signature.includes) {
      auto source = ReadExpandedOperatorSource(shaderDir, include);
      if (source.empty()) {
        *error = "SPIR-V section: cannot read the dependency '" + include + "'";
        return false;
      }
      includeSources.push_back(std::move(source));
    }
    const auto wrapper = BuildOperatorWrapperSource(signature.functionName.c_str(), returnType,
                                                    params, includeSources);
    std::string compileError = {};
    const auto words = CompileSPIRVLibraryModule(compiler, wrapper, signature.functionName.c_str(),
                                                 signature.functionName.c_str(), &compileError);
    if (words.empty()) {
      *error = "SPIR-V section: '" + signature.functionName + "' did not compile: " + compileError;
      return false;
    }
    // The module is linked at runtime against the manifest's parameter table, so the compiled
    // function type and that table must agree before the module enters the bundle. The wrapper
    // synthesis alone cannot prove this: GLSL implicit conversions let a mis-parsed parameter
    // compile while the callee keeps its real type.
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
