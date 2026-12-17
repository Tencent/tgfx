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
#include "gpu/ShaderBindingContract.h"
#include "gpu/printers/ShaderLanguageNaming.h"

namespace tgfx {
namespace StageText {
namespace {

/// The language's spelling of a declared type. The interface validation rejects a type no shell
/// can spell, so the fallback below is unreachable; the assert turns a validation gap into a
/// debug-build failure instead of a shader compiled against a type nothing uploads.
const char* DeclaredTypeName(const TextDialect& dialect, SLType type) {
  const char* name = ShellTypeName(dialect.language, type);
  DEBUG_ASSERT(name != nullptr);
  if (name == nullptr) {
    LOGE("StageText: type %d has no %u spelling", static_cast<int>(type),
         static_cast<unsigned>(dialect.language));
    return "float4";
  }
  return name;
}

}  // namespace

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

void AppendArrayType(std::string* out, const TextDialect& dialect, SLType type, uint32_t count) {
  if (count > 1) {
    out->append(dialect.arrayTypeName(type, count));
    return;
  }
  out->append(DeclaredTypeName(dialect, type));
}

void AppendLocalHead(std::string* out, const TextDialect& dialect, const char* name, SLType type,
                     uint32_t count) {
  out->append(dialect.indent);
  out->append(dialect.localKeyword);
  if (dialect.typedLocals) {
    if (count > 1 && dialect.arrayDimensionPlacement == ArrayDimensionPlacement::AfterName) {
      // The C-family declarators hang the array dimension off the name (float4 kernel[2]) rather
      // than off the type (float4[2] kernel), so the head spells the type, the name and the
      // dimension in that order and a type text alone cannot stand in for it.
      out->append(DeclaredTypeName(dialect, type));
      out->append(" ");
      out->append(name);
      out->append("[");
      out->append(std::to_string(count));
      out->append("]");
      return;
    }
    AppendArrayType(out, dialect, type, count);
    out->append(" ");
  }
  out->append(name);
}

const char* UniformBlockNameOf(const InterfaceIR& interface, ShaderStage stage) {
  for (const auto& block : interface.uniformBlocks) {
    if (block.stage == stage && !block.name.empty()) {
      return block.name.c_str();
    }
  }
  return stage == ShaderStage::Vertex ? VertexUniformBlockName : FragmentUniformBlockName;
}

void AppendUniformBlock(std::string* out, const TextDialect& dialect, const char* blockName,
                        ShaderStage stage, const std::vector<UniformIR>& uniforms) {
  if (uniforms.empty()) {
    return;
  }
  out->reserve(out->size() + uniforms.size() * 48);
  if (dialect.openUniformBlockAt != nullptr) {
    dialect.openUniformBlockAt(out, blockName,
                               dialect.uniformSlots[stage == ShaderStage::Vertex ? 0 : 1]);
  } else {
    dialect.openUniformBlock(out, blockName);
  }
  for (const auto& uniform : uniforms) {
    dialect.appendUniformMember(out, uniform, dialect);
  }
  out->append(dialect.uniformBlockClose);
}

void AppendUniformLocals(std::string* out, const TextDialect& dialect,
                         const std::vector<UniformIR>& uniforms, const char* source) {
  if (source == nullptr) {
    // The members are globals already (GLSL); no local carries them.
    return;
  }
  out->reserve(out->size() + uniforms.size() * 48);
  for (const auto& uniform : uniforms) {
    AppendLocalHead(out, dialect, uniform.name.c_str(), uniform.type, uniform.count);
    AppendParts(out, {" = ", source, uniform.name, ";\n"});
  }
}

void AppendAttributeLocals(std::string* out, const TextDialect& dialect,
                           const std::vector<AttributeIR>& attributes, const char* inputName) {
  out->reserve(out->size() + attributes.size() * 40);
  for (const auto& attribute : attributes) {
    AppendLocalHead(out, dialect, attribute.name.c_str(), attribute.type, 1);
    AppendParts(out, {" = ", inputName, ".", attribute.name, ";\n"});
  }
}

void AppendInputVaryingLocals(std::string* out, const TextDialect& dialect,
                              const std::vector<VaryingIR>& varyings, const char* inputName) {
  out->reserve(out->size() + varyings.size() * 40);
  for (const auto& varying : varyings) {
    AppendLocalHead(out, dialect, varying.name.c_str(), varying.type, 1);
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
