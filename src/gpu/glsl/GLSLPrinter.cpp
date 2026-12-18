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

#include "GLSLPrinter.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ShaderVar.h"
#include "gpu/glsl/GLSLShellFacts.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageText.h"

namespace tgfx {
namespace {

constexpr const char* BLOCK_INDENT = "    ";
constexpr size_t STAGE_RESERVE = 4096;
constexpr ShaderLibraryLanguage LANGUAGE = ShaderLibraryLanguage::GLSL;

// The precision qualifier of a declared type on a device that uses them.
const char* TypePrecision(SLType type) {
  switch (type) {
    case SLType::Float:
    case SLType::Float2:
    case SLType::Float3:
    case SLType::Float4:
    case SLType::Float2x2:
    case SLType::Float3x3:
    case SLType::Float4x4:
    case SLType::Int:
    case SLType::Int2:
    case SLType::Int3:
    case SLType::Int4:
      return "highp";
    case SLType::Half:
    case SLType::Half2:
    case SLType::Half3:
    case SLType::Half4:
      return "mediump";
    default:
      return "";
  }
}

const char* TypeModifierString(ShaderVar::TypeModifier modifier, ShaderStage stage) {
  switch (modifier) {
    case ShaderVar::TypeModifier::Attribute:
      return "in";
    case ShaderVar::TypeModifier::Varying:
      return stage == ShaderStage::Vertex ? "out" : "in";
    case ShaderVar::TypeModifier::FlatVarying:
      return stage == ShaderStage::Vertex ? "flat out" : "flat in";
    case ShaderVar::TypeModifier::Uniform:
      return "uniform";
    case ShaderVar::TypeModifier::Out:
      return "out";
    case ShaderVar::TypeModifier::InOut:
      return "inout";
    default:
      return "";
  }
}

void AppendPrecision(std::string* out, const TextDialect& dialect, SLType type) {
  if (!dialect.precisionModifiers) {
    return;
  }
  const char* precision = TypePrecision(type);
  if (precision[0] != '\0') {
    out->append(precision);
    out->append(" ");
  }
}

void AppendUniformBlockOpen(std::string* out, const char* blockName) {
  StageText::AppendParts(out, {"layout(std140) uniform ", blockName, " {\n"});
}

void AppendUniformMember(std::string* out, const UniformIR& uniform, const TextDialect& dialect) {
  out->append(BLOCK_INDENT);
  AppendPrecision(out, dialect, uniform.type);
  StageText::AppendParts(out, {ShellTypeName(LANGUAGE, uniform.type), " ", uniform.name});
  if (uniform.count > 1) {
    out->append("[");
    out->append(std::to_string(uniform.count));
    out->append("]");
  }
  out->append(";\n");
}

std::string ArrayTypeName(SLType type, uint32_t count) {
  return std::string(ShellTypeName(LANGUAGE, type)) + "[" + std::to_string(count) + "]";
}

void AppendLocalDeclaration(std::string* out, const char* indent, const char* name, SLType type,
                            Precision precision, const char* initializer) {
  StageText::AppendParts(out, {indent, ValuePrecisionPrefix(LANGUAGE, precision),
                               ShellTypeName(LANGUAGE, type), " ", name});
  if (initializer == nullptr) {
    return;
  }
  out->append(initializer[0] == '\0' ? " = " : " ");
  out->append(initializer);
}

// GLSL combines the texture and its sampler state in one value, so an operator that takes a
// sampler parameter receives it as the stage declared it and no pair follows.
std::string SamplerArguments(const std::string& name) {
  return name;
}

// GLSL combines the texture and its sampler state in one value, so the read names the sampler as
// the stage declared it and takes no pair.
void AppendSample(std::string* out, const std::string& sampler, const std::string& coord) {
  StageText::AppendParts(out, {"texture(", sampler, ", ", coord, ")"});
}

void AppendSampleLod(std::string* out, const std::string& sampler, const std::string& coord,
                     const std::string& level) {
  StageText::AppendParts(out, {"textureLod(", sampler, ", ", coord, ", ", level, ")"});
}

void AppendFetch(std::string* out, const std::string& sampler, const std::string& coord,
                 const std::string& level) {
  StageText::AppendParts(out, {"texelFetch(", sampler, ", ", coord, ", ", level, ")"});
}

void AppendSampleGrad(std::string* out, const std::string& sampler, const std::string& coord,
                      const std::string& dPdx, const std::string& dPdy) {
  StageText::AppendParts(out, {"textureGrad(", sampler, ", ", coord, ", ", dPdx, ", ", dPdy, ")"});
}

void AppendTextureSize(std::string* out, const std::string& sampler, const std::string& level) {
  StageText::AppendParts(out, {"textureSize(", sampler, ", ", level, ")"});
}

TextDialect MakeDialect(bool precisionModifiers) {
  TextDialect dialect = {};
  dialect.language = LANGUAGE;
  dialect.format = ShaderCodeFormat::GLSL;
  dialect.attributeBinding = AttributeBinding::ByName;
  dialect.dumpName = "opengl";
  dialect.dumpExtension = "glsl";
  dialect.indent = "  ";
  dialect.discardStatement = "discard;";
  dialect.loopCounterPrefix = "int ";
  dialect.typedLocals = true;
  dialect.precisionModifiers = precisionModifiers;
  dialect.openUniformBlock = AppendUniformBlockOpen;
  dialect.appendUniformMember = AppendUniformMember;
  dialect.arrayTypeName = ArrayTypeName;
  dialect.arrayDimensionPlacement = ArrayDimensionPlacement::AfterName;
  dialect.appendLocalDeclaration = AppendLocalDeclaration;
  dialect.appendSample = AppendSample;
  dialect.appendSampleLod = AppendSampleLod;
  dialect.appendFetch = AppendFetch;
  dialect.appendSampleGrad = AppendSampleGrad;
  dialect.appendTextureSize = AppendTextureSize;
  dialect.samplerArguments = SamplerArguments;
  // GLSL is the one language here that spells a rectangle or an external sampler read.
  dialect.supportsRectOrExternalSampler = true;
  // GLSL declares its interface at file scope, so the entry point declares nothing a local could
  // shadow.
  return dialect;
}

// Appends one global declaration: `{modifier }{precision }{type} {name};`.
void AppendGlobal(std::string* out, const TextDialect& dialect, const std::string& name,
                  SLType type, ShaderVar::TypeModifier modifier, ShaderStage stage) {
  const char* modifierText = TypeModifierString(modifier, stage);
  if (modifierText[0] != '\0') {
    out->append(modifierText);
    out->append(" ");
  }
  AppendPrecision(out, dialect, type);
  StageText::AppendParts(out, {ShellTypeName(LANGUAGE, type), " ", name, ";\n"});
}

}  // namespace

const TextDialect& GLSLPrinter::Dialect(bool precisionModifiers) {
  static const TextDialect withPrecision = MakeDialect(true);
  static const TextDialect withoutPrecision = MakeDialect(false);
  return precisionModifiers ? withPrecision : withoutPrecision;
}

const TextDialect& GLSLPrinter::Dialect(const ShaderCaps& caps) {
  return Dialect(caps.usesPrecisionModifiers);
}

std::string GLSLPrinter::PrintStage(const TextDialect& dialect, const StageShellInputs& inputs) {
  const auto declarations = CollectStageDeclarations(*inputs.interface, inputs.stage);
  const bool isVertex = inputs.stage == ShaderStage::Vertex;
  const char* blockName = StageText::UniformBlockNameOf(*inputs.interface, inputs.stage);
  // A varying is an output of the vertex stage and an input of the fragment stage.
  const auto varyingModifier =
      isVertex ? ShaderVar::TypeModifier::Varying : ShaderVar::TypeModifier::Varying;
  // The sections are written in their final order, each followed by one blank line: the version
  // block, uniforms, inputs, outputs, functions, then the body.
  std::string out = {};
  out.reserve(STAGE_RESERVE + inputs.body.size() + inputs.functions.size());
  auto appendVaryings = [&] {
    for (const auto& varying : declarations.varyings) {
      AppendGlobal(&out, dialect, varying.name, varying.type,
                   varying.flat ? ShaderVar::TypeModifier::FlatVarying : varyingModifier,
                   inputs.stage);
    }
  };
  size_t sectionStart = 0;
  auto closeSection = [&] {
    if (out.size() > sectionStart) {
      out.push_back('\n');
    }
    sectionStart = out.size();
  };
  if (inputs.glslFacts != nullptr) {
    StageText::AppendSection(&out, inputs.glslFacts->versionDecl);
    StageText::AppendSection(&out, inputs.glslFacts->extensions);
    StageText::AppendSection(&out, inputs.glslFacts->precisionQualifier);
  }
  sectionStart = out.size();
  StageText::AppendUniformBlock(&out, dialect, blockName, inputs.stage, declarations.uniforms);
  for (const auto& sampler : declarations.samplers) {
    AppendGlobal(&out, dialect, sampler.name, sampler.type, ShaderVar::TypeModifier::Uniform,
                 inputs.stage);
  }
  closeSection();
  if (!isVertex) {
    appendVaryings();
  }
  for (const auto& attribute : declarations.attributes) {
    AppendGlobal(&out, dialect, attribute.name, attribute.type, ShaderVar::TypeModifier::Attribute,
                 inputs.stage);
  }
  closeSection();
  for (const auto& output :
       inputs.glslFacts != nullptr ? inputs.glslFacts->outputs : std::vector<ShaderVar>{}) {
    AppendGlobal(&out, dialect, output.name(), output.type(), output.modifier(), inputs.stage);
  }
  if (isVertex) {
    appendVaryings();
  }
  closeSection();
  // The library text ends with its own line break, and the section adds one more.
  StageText::AppendSection(&out, inputs.functions);
  // The body carries no closing brace: this shell opens the function and closes it.
  out.append("void main() {\n");
  out.append(inputs.body);
  out.append("}\n");
  return out;
}

}  // namespace tgfx
