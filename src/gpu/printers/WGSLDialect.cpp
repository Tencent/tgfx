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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/printers/WGSLDialect.h"
#include <algorithm>
#include <string>
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageText.h"
#include "gpu/shaders/contract/WGSLReservedWords.h"

namespace tgfx {
namespace {

bool IsReservedName(std::string_view name) {
  // Keep sorted for binary search.
  // clang-format off
  static constexpr std::string_view keywords[] = {
      "alias", "array", "atomic", "bool", "break", "case", "const", "const_assert", "continue",
      "continuing", "default", "diagnostic", "discard", "else", "enable", "f16", "f32", "false",
      "fn", "for", "i32", "if", "let", "loop", "mat2x2", "mat3x3", "mat4x4", "override",
      "requires", "return", "sampler", "struct", "switch", "texture_2d", "true", "u32", "uniform",
      "var", "vec2", "vec3", "vec4", "while"
  };
  // clang-format on
  return IsWgslReservedWord(name) || name == "_" || name.substr(0, 2) == "__" ||
         std::binary_search(std::begin(keywords), std::end(keywords), name);
}

constexpr ShaderLibraryLanguage LANGUAGE = ShaderLibraryLanguage::WGSL;

void AppendLocalDeclaration(std::string* out, const char* indent, const char* name, SLType type,
                            Precision, const char* initializer) {
  StageText::AppendParts(out, {indent, "var ", name});
  if (initializer == nullptr) {
    // WGSL has no uninitialized form: a plain local declares its type and the body assigns it.
    StageText::AppendParts(out, {": ", WGSLTypeName(type)});
    return;
  }
  out->append(" = ");
  out->append(initializer);
}

void AppendSample(std::string* out, const SamplerNames& names, const std::string& coord) {
  StageText::AppendParts(out,
                         {"textureSample(", names.texture, ", ", names.sampler, ", ", coord, ")"});
}

TextDialect MakeDialect() {
  TextDialect dialect = {};
  dialect.language = LANGUAGE;
  dialect.isReserved = IsReservedName;
  dialect.format = ShaderCodeFormat::WGSL;
  dialect.uniformSlots[0] = VERTEX_UBO_BINDING_POINT;
  dialect.uniformSlots[1] = FRAGMENT_UBO_BINDING_POINT;
  dialect.attributeBinding = AttributeBinding::ByLocation;
  dialect.dumpName = "webgpu";
  dialect.dumpExtension = "wgsl";
  dialect.indent = "  ";
  dialect.positionTarget = "out.position";
  dialect.flipPositionY = true;
  dialect.discardStatement = "discard;";
  dialect.loopCounterPrefix = "var ";
  // WGSL removed the increment and decrement operators, so the loop update must spell the
  // compound assignment instead of i++.
  dialect.incrementShorthand = false;
  dialect.vertexNames = {"main", "VertexIn", "VertexOut", "in", "out", "vb"};
  dialect.fragmentNames = {"main", "FragmentIn", "in", "fb"};
  dialect.positionMember = "position";
  dialect.samplerSuffix = "_Sampler";
  dialect.localKeyword = "let ";
  dialect.typedLocals = false;
  dialect.appendLocalDeclaration = AppendLocalDeclaration;
  dialect.appendSample = AppendSample;
  return dialect;
}

}  // namespace

const char* WGSLTypeName(SLType type) {
  return ShellTypeName(LANGUAGE, type);
}

const TextDialect& WGSLDialect() {
  static const TextDialect dialect = MakeDialect();
  return dialect;
}

}  // namespace tgfx
