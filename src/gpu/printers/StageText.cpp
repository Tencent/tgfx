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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "StageText.h"
#include "core/utils/Log.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageNames.h"

namespace tgfx {
namespace StageText {
template <typename Entry>
static bool HasTypeMapping(const TextDialect& dialect, const Entry& entry) {
  if (!ShellTypeName(dialect.language, entry.type)) {
    LOGE("No shader type mapping for %s", entry.name.c_str());
    return false;
  }
  return true;
}

static bool CanDeclare(const TextDialect& dialect, const StageDeclarations& declarations) {
  for (const auto* uniform : declarations.uniforms) {
    if (!HasTypeMapping(dialect, *uniform)) return false;
  }
  for (const auto& attribute : declarations.attributes) {
    if (!HasTypeMapping(dialect, attribute)) return false;
  }
  for (const auto& varying : declarations.varyings) {
    if (!HasTypeMapping(dialect, varying)) return false;
  }
  for (const auto& sampler : declarations.samplers) {
    if (!dialect.supportsSampler(sampler.type)) {
      LOGE("Unsupported texture target for %s", sampler.name.c_str());
      return false;
    }
    if (!HasTypeMapping(dialect, sampler)) return false;
  }
  return true;
}

std::optional<PreparedStage> Prepare(const TextDialect& dialect, const StageShellInputs& inputs,
                                     StageNames& fallback) {
  if (!inputs.interface) {
    return std::nullopt;
  }
  const auto* names = inputs.names;
  if (!names) {
    std::string error;
    if (!fallback.build(*inputs.interface, inputs.stage, dialect, &error)) {
      LOGE("Cannot declare shader interface: %s", error.c_str());
      return std::nullopt;
    }
    names = &fallback;
  }
  PreparedStage stage{*names, CollectStageDeclarations(*inputs.interface, inputs.stage)};
  if (!CanDeclare(dialect, stage.declarations)) {
    return std::nullopt;
  }
  return stage;
}

void AppendSection(std::string* out, std::string_view section) {
  if (section.empty()) {
    return;
  }
  out->append(section);
  out->append("\n");
}

void AppendParts(std::string* out, std::initializer_list<std::string_view> parts) {
  for (const auto part : parts) {
    out->append(part);
  }
}

static void AppendLocalHead(std::string* out, const TextDialect& dialect, const char* name,
                            SLType type) {
  AppendParts(out, {dialect.indent, dialect.localKeyword});
  if (dialect.typedLocals) {
    AppendParts(out, {ShellTypeName(dialect.language, type), " "});
  }
  out->append(name);
}

void AppendAttributeLocals(std::string* out, const TextDialect& dialect,
                           const std::vector<AttributeIR>& attributes, const char* inputName) {
  out->reserve(out->size() + attributes.size() * 40);
  for (const auto& attribute : attributes) {
    AppendLocalHead(out, dialect, attribute.name.c_str(), attribute.type);
    AppendParts(out, {" = ", inputName, ".", attribute.name, ";\n"});
  }
}

void AppendInputVaryingLocals(std::string* out, const TextDialect& dialect,
                              const std::vector<VaryingIR>& varyings, const char* inputName) {
  out->reserve(out->size() + varyings.size() * 40);
  for (const auto& varying : varyings) {
    AppendLocalHead(out, dialect, varying.name.c_str(), varying.type);
    AppendParts(out, {" = ", inputName, ".", varying.name, ";\n"});
  }
}

void AppendZeroVaryingLocals(std::string* out, const TextDialect& dialect,
                             const std::vector<VaryingIR>& varyings) {
  out->reserve(out->size() + varyings.size() * 40);
  // An empty initializer means the language declares the local without one.
  const char* initializer = dialect.zeroInitializer[0] != '\0' ? dialect.zeroInitializer : nullptr;
  for (const auto& varying : varyings) {
    dialect.appendLocalDeclaration(out, dialect.indent, varying.name.c_str(), varying.type,
                                   varying.precision, initializer);
    out->append(";\n");
  }
}

void AppendVaryingStores(std::string* out, const TextDialect& dialect,
                         const std::vector<VaryingIR>& varyings, const char* outputName) {
  out->reserve(out->size() + varyings.size() * 40);
  for (const auto& varying : varyings) {
    AppendParts(out, {dialect.indent, outputName, ".", varying.name, " = ", varying.name, ";\n"});
  }
}

}  // namespace StageText
}  // namespace tgfx
