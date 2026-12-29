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
#include <algorithm>
#include "gpu/ShaderBindingContract.h"
#include "gpu/ShaderCaps.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageNames.h"
#include "gpu/printers/StageText.h"

namespace tgfx {
namespace {

bool IsReservedName(std::string_view name) {
  // Keep sorted for binary search.
  // clang-format off
  static constexpr std::string_view keywords[] = {
      "attribute", "bool", "break", "bvec2", "bvec3", "bvec4", "case", "centroid", "class",
      "const", "continue", "default", "discard", "do", "double", "else", "false", "flat", "float",
      "for", "highp", "if", "in", "inline", "inout", "int", "interface", "invariant", "ivec2",
      "ivec3", "ivec4", "layout", "lowp", "mat2", "mat2x2", "mat2x3", "mat2x4", "mat3", "mat3x2",
      "mat3x3", "mat3x4", "mat4", "mat4x2", "mat4x3", "mat4x4", "mediump", "noperspective", "out",
      "precision", "return", "sampler2D", "sampler2DArray", "sampler2DRect", "sampler2DShadow",
      "sampler3D", "samplerCube", "samplerExternalOES", "smooth", "struct", "switch", "texture",
      "true", "uint", "uniform", "unsigned", "uvec2", "uvec3", "uvec4", "varying", "vec2", "vec3",
      "vec4", "void", "while"
  };
  // clang-format on
  return name.substr(0, 3) == "gl_" ||
         std::binary_search(std::begin(keywords), std::end(keywords), name);
}

constexpr const char* BLOCK_INDENT = "    ";
constexpr size_t STAGE_RESERVE = 4096;
constexpr ShaderLibraryLanguage LANGUAGE = ShaderLibraryLanguage::GLSL;
// The output a fetch extension that reads a built-in input writes through, so the name the body
// reads and writes can stay a local seeded from that input.
constexpr const char* FETCH_COLOR_OUTPUT_NAME = "tgfx_FetchColorOutput";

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

enum class TypeModifier { Attribute, Varying, FlatVarying, Uniform, Out, InOut };

const char* TypeModifierString(TypeModifier modifier, ShaderStage stage) {
  switch (modifier) {
    case TypeModifier::Attribute:
      return "in";
    case TypeModifier::Varying:
      return stage == ShaderStage::Vertex ? "out" : "in";
    case TypeModifier::FlatVarying:
      return stage == ShaderStage::Vertex ? "flat out" : "flat in";
    case TypeModifier::Uniform:
      return "uniform";
    case TypeModifier::Out:
      return "out";
    case TypeModifier::InOut:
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

void AppendSample(std::string* out, const SamplerNames& names, const std::string& coord) {
  StageText::AppendParts(out, {"texture(", names.texture, ", ", coord, ")"});
}

TextDialect MakeDialect(bool precisionModifiers) {
  TextDialect dialect = {};
  dialect.language = LANGUAGE;
  dialect.isReserved = IsReservedName;
  dialect.format = ShaderCodeFormat::GLSL;
  dialect.attributeBinding = AttributeBinding::ByName;
  dialect.dumpName = "opengl";
  dialect.dumpExtension = "glsl";
  dialect.indent = "  ";
  dialect.discardStatement = "discard;";
  dialect.loopCounterPrefix = "int ";
  dialect.typedLocals = true;
  dialect.precisionModifiers = precisionModifiers;
  dialect.appendLocalDeclaration = AppendLocalDeclaration;
  dialect.appendSample = AppendSample;
  // GLSL is the one language here that spells a rectangle or an external sampler read.
  dialect.supportsRectangle = true;
  dialect.supportsExternal = true;
  // A fetch extension that reads a built-in input makes the shell declare the color name the body
  // reads as a local of the entry point, so the name pool keeps it and the output's name out.
  dialect.vertexNames = {"main", "gl_Position"};
  dialect.fragmentNames = {"main", FETCH_COLOR_OUTPUT_NAME};
  return dialect;
}

// Appends one global declaration: `{modifier }{precision }{type} {name};`.
void AppendGlobal(std::string* out, const TextDialect& dialect, const std::string& name,
                  SLType type, TypeModifier modifier, ShaderStage stage) {
  const char* modifierText = TypeModifierString(modifier, stage);
  if (modifierText[0] != '\0') {
    out->append(modifierText);
    out->append(" ");
  }
  AppendPrecision(out, dialect, type);
  StageText::AppendParts(out, {ShellTypeName(LANGUAGE, type), " ", name, ";\n"});
}

void AppendVaryings(std::string* out, const TextDialect& dialect,
                    const StageDeclarations& declarations, ShaderStage stage) {
  for (const auto& varying : declarations.varyings) {
    AppendGlobal(out, dialect, varying.name, varying.type,
                 varying.flat ? TypeModifier::FlatVarying : TypeModifier::Varying, stage);
  }
}

void CloseSection(std::string* out, size_t* start) {
  if (out->size() > *start) {
    out->push_back('\n');
  }
  *start = out->size();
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
  StageNames fallback;
  const auto* names = fallback.resolve(dialect, inputs);
  if (!names) {
    return {};
  }
  const auto declarations = CollectStageDeclarations(*inputs.interface, inputs.stage);
  if (!StageText::CanDeclare(dialect, declarations)) {
    return {};
  }
  const bool isVertex = inputs.stage == ShaderStage::Vertex;
  const char* blockName = isVertex ? VertexUniformBlockName : FragmentUniformBlockName;
  // The sections are written in their final order, each followed by one blank line: the version
  // block, uniforms, inputs, outputs, functions, then the body.
  std::string out = {};
  out.reserve(STAGE_RESERVE + inputs.body.size() + inputs.functions.size());
  size_t sectionStart = 0;
  if (!inputs.caps) {
    return {};
  }
  const auto& caps = *inputs.caps;
  const bool fetch = !isVertex && inputs.readsDestinationColor && caps.frameBufferFetchSupport &&
                     !caps.frameBufferFetchUsesSubpassInput &&
                     !caps.frameBufferFetchExtensionString.empty();
  const bool fetchFromInput = fetch && !caps.frameBufferFetchInputName.empty();
  StageText::AppendSection(&out, caps.versionDeclString);
  std::string extensions;
  for (const auto& sampler : declarations.samplers) {
    if (sampler.type == SLType::TextureExternalSampler) {
      extensions += "#extension GL_OES_EGL_image_external_essl3: require\n";
      break;
    }
  }
  if (fetch) {
    extensions += "#extension " + caps.frameBufferFetchExtensionString + ": require\n";
  }
  StageText::AppendSection(&out, extensions);
  StageText::AppendSection(&out, caps.precisionQualifier());
  sectionStart = out.size();
  if (!declarations.uniforms.empty()) {
    AppendUniformBlockOpen(&out, blockName);
    for (const auto& member : declarations.uniforms) {
      AppendUniformMember(&out, member, dialect);
    }
    out.append("};\n");
  }
  for (size_t i = 0; i < declarations.samplers.size(); ++i) {
    AppendGlobal(&out, dialect, names->sampler(i).texture, declarations.samplers[i].type,
                 TypeModifier::Uniform, inputs.stage);
  }
  CloseSection(&out, &sectionStart);
  if (!isVertex) {
    AppendVaryings(&out, dialect, declarations, inputs.stage);
  }
  for (const auto& attribute : declarations.attributes) {
    AppendGlobal(&out, dialect, attribute.name, attribute.type, TypeModifier::Attribute,
                 inputs.stage);
  }
  CloseSection(&out, &sectionStart);
  if (isVertex) {
    AppendVaryings(&out, dialect, declarations, inputs.stage);
  } else if (fetchFromInput) {
    // The extension reads a built-in input, which cannot be declared inout: the output stays a
    // plain out and the entry point seeds the color name the body reads from that input.
    AppendGlobal(&out, dialect, FETCH_COLOR_OUTPUT_NAME, SLType::Float4, TypeModifier::Out,
                 inputs.stage);
  } else {
    AppendGlobal(&out, dialect, CUSTOM_COLOR_OUTPUT_NAME, SLType::Float4,
                 fetch ? TypeModifier::InOut : TypeModifier::Out, inputs.stage);
  }
  CloseSection(&out, &sectionStart);
  // The library text ends with its own line break, and the section adds one more.
  StageText::AppendSection(&out, inputs.functions);
  // The body carries no closing brace: this shell opens the function and closes it.
  out.append("void main() {\n");
  if (fetchFromInput) {
    StageText::AppendParts(&out, {dialect.indent, "vec4 ", CUSTOM_COLOR_OUTPUT_NAME, " = ",
                                  caps.frameBufferFetchInputName, ";\n"});
  }
  out.append(inputs.body);
  if (fetchFromInput) {
    StageText::AppendParts(
        &out, {dialect.indent, FETCH_COLOR_OUTPUT_NAME, " = ", CUSTOM_COLOR_OUTPUT_NAME, ";\n"});
  }
  out.append("}\n");
  return out;
}

}  // namespace tgfx
