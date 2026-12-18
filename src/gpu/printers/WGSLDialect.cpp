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
#include <string>
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageText.h"

namespace tgfx {
namespace {

constexpr ShaderLibraryLanguage LANGUAGE = ShaderLibraryLanguage::WGSL;

void AppendUniformBlockOpen(std::string* out, const char* blockName) {
  StageText::AppendParts(out, {"struct ", blockName, " {\n"});
}

void AppendUniformMember(std::string* out, const UniformIR& uniform, const TextDialect& dialect) {
  StageText::AppendParts(out, {dialect.indent, uniform.name, ": "});
  StageText::AppendArrayType(out, dialect, uniform.type, uniform.count);
  out->append(",\n");
}

std::string ArrayTypeName(SLType type, uint32_t count) {
  return std::string("array<") + WGSLTypeName(type) + ", " + std::to_string(count) + ">";
}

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

// The texture and its sampler state reach an operator as two parameters, spelled the way the shell
// declares the two bindings.
std::string SamplerArguments(const std::string& name) {
  return name + ", " + name + "_Sampler";
}

// WGSL addresses the texture and the sampler state as two resources: the shell declares the pair
// as the name and the name with _Sampler, so the call passes the same two names.
void AppendSample(std::string* out, const std::string& sampler, const std::string& coord) {
  StageText::AppendParts(out, {"textureSample(", sampler, ", ", sampler, "_Sampler, ", coord, ")"});
}

void AppendSampleLod(std::string* out, const std::string& sampler, const std::string& coord,
                     const std::string& level) {
  StageText::AppendParts(
      out, {"textureSampleLevel(", sampler, ", ", sampler, "_Sampler, ", coord, ", ", level, ")"});
}

void AppendFetch(std::string* out, const std::string& sampler, const std::string& coord,
                 const std::string& level) {
  StageText::AppendParts(out, {"textureLoad(", sampler, ", ", coord, ", ", level, ")"});
}

void AppendSampleGrad(std::string* out, const std::string& sampler, const std::string& coord,
                      const std::string& dPdx, const std::string& dPdy) {
  StageText::AppendParts(out, {"textureSampleGrad(", sampler, ", ", sampler, "_Sampler, ", coord,
                               ", ", dPdx, ", ", dPdy, ")"});
}

void AppendTextureSize(std::string* out, const std::string& sampler, const std::string& level) {
  StageText::AppendParts(out, {"vec2<i32>(textureDimensions(", sampler, ", i32(", level, ")))"});
}

TextDialect MakeDialect() {
  TextDialect dialect = {};
  dialect.language = LANGUAGE;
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
  dialect.shiftAmountCast = "u32";
  dialect.shellLocals[0] = "in";
  dialect.shellLocals[1] = "out";
  dialect.shellLocals[2] = "vb";
  dialect.shellLocals[3] = "fb";
  dialect.shellLocalCount = 4;
  dialect.localKeyword = "let ";
  dialect.typedLocals = false;
  dialect.vertexUniformSource = "vb.";
  dialect.fragmentUniformSource = "fb.";
  dialect.openUniformBlock = AppendUniformBlockOpen;
  dialect.appendUniformMember = AppendUniformMember;
  dialect.arrayTypeName = ArrayTypeName;
  dialect.arrayDimensionPlacement = ArrayDimensionPlacement::InType;
  dialect.appendLocalDeclaration = AppendLocalDeclaration;
  dialect.appendSample = AppendSample;
  dialect.appendSampleLod = AppendSampleLod;
  dialect.appendFetch = AppendFetch;
  dialect.appendSampleGrad = AppendSampleGrad;
  dialect.appendTextureSize = AppendTextureSize;
  dialect.samplerArguments = SamplerArguments;
  return dialect;
}

}  // namespace

const char* WGSLTypeName(SLType type) {
  const char* name = ShellTypeName(LANGUAGE, type);
  DEBUG_ASSERT(name != nullptr);
  return name != nullptr ? name : "vec4<f32>";
}

const TextDialect& WGSLDialect() {
  static const TextDialect dialect = MakeDialect();
  return dialect;
}

}  // namespace tgfx
