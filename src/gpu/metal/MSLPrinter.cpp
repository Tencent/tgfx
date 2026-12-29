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

#include "MSLPrinter.h"
#include <algorithm>
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/StageNames.h"
#include "gpu/printers/StageText.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "tgfx/gpu/RenderPipeline.h"

namespace tgfx {
namespace {

bool IsReservedName(std::string_view name) {
  // Keep sorted for binary search.
  // clang-format off
  static constexpr std::string_view keywords[] = {
      "alignas", "alignof", "auto", "bool", "bool2", "bool3", "bool4", "break", "case", "char",
      "class", "const", "constant", "constexpr", "continue", "default", "delete", "device",
      "discard_fragment", "do", "double", "else", "enum", "explicit", "extern", "false", "float",
      "float2", "float2x2", "float2x3", "float2x4", "float3", "float3x2", "float3x3", "float3x4",
      "float4", "float4x2", "float4x3", "float4x4", "for", "fragment", "friend", "half", "half2",
      "half2x2", "half2x3", "half2x4", "half3", "half3x2", "half3x3", "half3x4", "half4",
      "half4x2", "half4x3", "half4x4", "if", "inline", "int", "int2", "int3", "int4", "kernel",
      "long", "namespace", "new", "operator", "private", "protected", "public", "register",
      "return", "sampler", "short", "signed", "sizeof", "static", "struct", "switch", "template",
      "texture2d", "this", "thread", "threadgroup", "true", "typedef", "typename", "uint",
      "uint2", "uint3", "uint4", "union", "unsigned", "using", "vertex", "virtual", "void",
      "volatile", "while"
  };
  // clang-format on
  return std::binary_search(std::begin(keywords), std::end(keywords), name);
}

constexpr size_t STAGE_RESERVE = 4096;
constexpr ShaderLibraryLanguage LANGUAGE = ShaderLibraryLanguage::MSL;

const char* TypeName(SLType type) {
  return ShellTypeName(LANGUAGE, type);
}

void AppendUniformBlockOpen(std::string* out, const char* blockName) {
  StageText::AppendParts(out, {"struct ", blockName, " {\n"});
}

void AppendArrayType(std::string* out, SLType type, uint32_t count) {
  if (count > 1) {
    StageText::AppendParts(out,
                           {"spvUnsafeArray<", TypeName(type), ", ", std::to_string(count), ">"});
  } else {
    out->append(TypeName(type));
  }
}

const char* PackedTypeName(SLType type) {
  return type == SLType::Int3 ? "packed_int3" : "packed_float3";
}

// One member's place in the emitted struct: the spelling it takes and the inert padding that has
// to precede it so MSL's own layout reaches the std140 offset the CPU upload wrote.
struct MslBlockMember {
  const UniformIR* uniform = nullptr;
  bool packed = false;
  bool widened = false;
  uint32_t padBefore = 0;
};

// Resolve the target spelling once for both the block and its local copies.
bool SolveMslBlockLayout(const std::vector<UniformIR>& uniforms,
                         std::vector<MslBlockMember>* members) {
  members->reserve(uniforms.size());
  uint32_t cursor = 0;
  uint32_t nativeEnd = 0;
  for (size_t index = 0; index < uniforms.size(); ++index) {
    const auto& uniform = uniforms[index];
    const auto layout = Std140LayoutOf(uniform.type);
    const auto expected = PlaceStd140Member(cursor, layout, uniform.count);
    if (!expected.size || uniform.type == SLType::Float2x2 || uniform.offset != expected.offset ||
        uniform.size != expected.size || uniform.arrayStride != layout.arrayStride) {
      return false;
    }
    cursor = expected.offset + expected.size;
    MslBlockMember member{&uniform};
    member.widened = Std140ArrayNeedsWidening(uniform.type, uniform.count);
    // Native float3 and int3 occupy 16 bytes. Use a packed vector when a fourth
    // component would extend into the next member or beyond the logical end.
    const bool triple =
        uniform.count == 1 && (uniform.type == SLType::Float3 || uniform.type == SLType::Int3);
    const auto next = index + 1 < uniforms.size() ? uniforms[index + 1].offset : cursor;
    member.packed = triple && next < uniform.offset + 16;
    const auto alignment = member.packed ? 4u : (uniform.count > 1 ? 16u : layout.alignment);
    const auto aligned = Std140AlignUp(nativeEnd, alignment);
    if (aligned > uniform.offset) return false;
    if (aligned < uniform.offset) {
      member.padBefore = uniform.offset - nativeEnd;
    }
    nativeEnd = triple && !member.packed ? uniform.offset + 16 : cursor;
    members->push_back(member);
  }
  return true;
}

void AppendUniformBlockMembers(std::string* out, const std::vector<MslBlockMember>& members,
                               const TextDialect& dialect) {
  for (size_t index = 0; index < members.size(); ++index) {
    const auto& member = members[index];
    if (member.padBefore > 0) {
      StageText::AppendParts(out, {dialect.indent, "char _m", std::to_string(index), "_pad[",
                                   std::to_string(member.padBefore), "];\n"});
    }
    out->append(dialect.indent);
    if (member.packed) {
      StageText::AppendParts(
          out, {PackedTypeName(member.uniform->type), " ", member.uniform->name, ";\n"});
      continue;
    }
    if (member.widened) {
      AppendArrayType(out, Std140WidenedElement(member.uniform->type), member.uniform->count);
      StageText::AppendParts(out, {" ", member.uniform->name, ";\n"});
      continue;
    }
    AppendArrayType(out, member.uniform->type, member.uniform->count);
    StageText::AppendParts(out, {" ", member.uniform->name, ";\n"});
  }
}

void AppendUniformLocals(std::string* out, const std::vector<MslBlockMember>& members,
                         const char* source, const TextDialect& dialect) {
  for (const auto& member : members) {
    const auto& uniform = *member.uniform;
    out->append(dialect.indent);
    AppendArrayType(out, uniform.type, uniform.count);
    StageText::AppendParts(out, {" ", uniform.name});
    if (member.packed) {
      // A packed member widens back to the type the body reads.
      StageText::AppendParts(out,
                             {" = ", TypeName(uniform.type), "(", source, uniform.name, ");\n"});
      continue;
    }
    if (member.widened) {
      // The member carries four-component elements; the local keeps the logical type and copies
      // the components it reads out of each one.
      StageText::AppendParts(
          out, {";\n", dialect.indent, "for (uint i = 0; i < ", std::to_string(uniform.count),
                "; ++i) {\n", dialect.indent, dialect.indent, uniform.name, "[i] = ", source,
                uniform.name, "[i].", Std140WidenedComponents(uniform.type), ";\n", dialect.indent,
                "}\n"});
      continue;
    }
    StageText::AppendParts(out, {" = ", source, uniform.name, ";\n"});
  }
}

void AppendLocalDeclaration(std::string* out, const char* indent, const char* name, SLType type,
                            Precision, const char* initializer) {
  StageText::AppendParts(out, {indent, TypeName(type), " ", name});
  if (initializer == nullptr) {
    return;
  }
  out->append(initializer[0] == '\0' ? " = " : " ");
  out->append(initializer);
}

void AppendSample(std::string* out, const SamplerNames& names, const std::string& coord) {
  StageText::AppendParts(out, {names.texture, ".sample(", names.sampler, ", ", coord, ")"});
}

TextDialect MakeDialect() {
  TextDialect dialect = {};
  dialect.language = LANGUAGE;
  dialect.isReserved = IsReservedName;
  dialect.format = ShaderCodeFormat::MSL;
  dialect.uniformSlots[0] = 0;
  dialect.uniformSlots[1] = 0;
  dialect.attributeBinding = AttributeBinding::ByName;
  dialect.dumpName = "metal";
  dialect.dumpExtension = "metal";
  dialect.indent = "    ";
  dialect.positionTarget = "out.position";
  dialect.flipPositionY = true;
  dialect.vertexNames = {"main0", "VertexAttributes", "VertexOut", "in", "out", "vb"};
  dialect.fragmentNames = {"main0", "main0_out", "FragmentIn", "in", "out", "fb", "tgfx_DstColor"};
  dialect.positionMember = "position";
  dialect.textureSuffix = "_t";
  dialect.samplerSuffix = "_s";
  dialect.discardStatement = "discard_fragment();";
  dialect.loopCounterPrefix = "int ";
  dialect.typedLocals = true;
  dialect.zeroInitializer = "= {}";
  dialect.appendLocalDeclaration = AppendLocalDeclaration;
  dialect.appendSample = AppendSample;
  return dialect;
}

/// Appends one varying member of a stage input or output struct.
void AppendVaryingMember(std::string* out, const TextDialect& dialect, const VaryingIR& varying) {
  StageText::AppendParts(out, {dialect.indent, TypeName(varying.type), " ", varying.name});
  if (varying.flat) {
    out->append(" [[flat]]");
  }
  out->append(";\n");
}

/// Appends the samplers of the entry point's parameter list: the texture and its sampler state
/// share one slot.
void AppendSamplerParameters(std::string* out, const std::vector<SamplerIR>& samplers,
                             const StageNames& names) {
  for (size_t index = 0; index < samplers.size(); ++index) {
    const auto& sampler = samplers[index];
    if (index > 0) {
      out->append(", ");
    }
    const auto slot = std::to_string(sampler.binding);
    StageText::AppendParts(
        out, {"texture2d<float> ", names.sampler(index).texture, " [[texture(", slot,
              ")]], sampler ", names.sampler(index).sampler, " [[sampler(", slot, ")]]"});
  }
}

/// Whether any uniform declares an array, which is the one place the translator's array wrapper
/// type is referenced: the wrapper is spelled for the uniform block's member, and a stage without
/// an array member never names it.
bool AnyUniformIsArray(const std::vector<UniformIR>& uniforms) {
  for (const auto& uniform : uniforms) {
    if (uniform.count > 1) {
      return true;
    }
  }
  return false;
}

}  // namespace

const TextDialect& MSLPrinter::Dialect() {
  static const TextDialect dialect = MakeDialect();
  return dialect;
}

std::string MSLPrinter::PrintStage(const TextDialect& dialect, const StageShellInputs& inputs) {
  StageNames fallback;
  const auto* names = fallback.resolve(dialect, inputs);
  if (!names) {
    return {};
  }
  const auto declarations = CollectStageDeclarations(*inputs.interface, inputs.stage);
  if (!StageText::CanDeclare(dialect, declarations)) {
    return {};
  }
  const auto& uniforms = declarations.uniforms;
  std::vector<MslBlockMember> members;
  if (!SolveMslBlockLayout(uniforms, &members)) {
    LOGE("MSL cannot reproduce the uniform block layout");
    return {};
  }
  const bool isVertex = inputs.stage == ShaderStage::Vertex;
  const char* blockName = isVertex ? VertexUniformBlockName : FragmentUniformBlockName;
  const char* uniformSource = isVertex ? "vb." : "fb.";

  std::string out = {};
  out.reserve(STAGE_RESERVE + inputs.body.size() + inputs.functions.size());
  out.append("#include <metal_stdlib>\n#include <simd/simd.h>\n\nusing namespace metal;\n\n");
  // The array wrapper the translator emits for an array uniform has to precede the struct that
  // declares it, so this stage pulls it here and only when its uniform block declares one. The
  // per-function helpers the translator emitted (the GLSL mod() is the one that occurs) arrive
  // through the requires edge the bundle records on each function that needs one, which places
  // them ahead of that function rather than ahead of every struct.
  if (AnyUniformIsArray(uniforms)) {
    if (!ShaderLibraryBundle::Get().appendMslArraySupport(&out)) {
      // The wrapper precedes every struct that declares an array uniform; a missing entry would
      // surface as a driver error inside the generated text.
      return {};
    }
    out.push_back('\n');
  }
  if (!uniforms.empty()) {
    AppendUniformBlockOpen(&out, blockName);
    AppendUniformBlockMembers(&out, members, dialect);
    out.append("};\n");
  }
  if (isVertex) {
    if (!declarations.attributes.empty()) {
      StageText::AppendParts(&out, {"struct VertexAttributes {\n"});
      for (const auto& attribute : declarations.attributes) {
        StageText::AppendParts(
            &out, {dialect.indent, TypeName(attribute.type), " ", attribute.name, " [[attribute(",
                   std::to_string(attribute.location), ")]];\n"});
      }
      out.append("};\n\n");
    }
    out.append("struct VertexOut {\n");
    StageText::AppendParts(&out, {dialect.indent, "float4 position [[position]];\n"});
    for (const auto& varying : declarations.varyings) {
      AppendVaryingMember(&out, dialect, varying);
    }
    out.append("};\n\n");
  } else {
    out.append("struct FragmentIn {\n");
    StageText::AppendParts(&out, {dialect.indent, "float4 position [[position]];\n"});
    for (const auto& varying : declarations.varyings) {
      AppendVaryingMember(&out, dialect, varying);
    }
    out.append("};\n\n");
  }
  StageText::AppendSection(&out, inputs.functions);

  if (isVertex) {
    out.append("vertex VertexOut main0(");
    if (!declarations.attributes.empty()) {
      out.append("VertexAttributes in [[stage_in]]");
    }
    if (!uniforms.empty()) {
      StageText::AppendParts(&out,
                             {declarations.attributes.empty() ? "" : ", ", "constant ", blockName,
                              "& vb [[buffer(", std::to_string(dialect.uniformSlots[0]), ")]]"});
    }
    out.append(") {\n");
    StageText::AppendParts(&out, {dialect.indent, "VertexOut out = {};\n"});
    StageText::AppendAttributeLocals(&out, dialect, declarations.attributes, "in");
    AppendUniformLocals(&out, members, uniformSource, dialect);
    StageText::AppendZeroVaryingLocals(&out, dialect, declarations.varyings);
    out.append(inputs.body);
    StageText::AppendVaryingStores(&out, dialect, declarations.varyings, "out");
    StageText::AppendParts(&out, {dialect.indent, "return out;\n", "}\n"});
    return out;
  }

  // Metal's programmable blending wants the color as an output struct member and the fetched
  // destination as a separate [[color(0)]] input (the shape SPIRV-Cross emits); a single inout
  // parameter compiles but its write never lands.
  StageText::AppendParts(&out, {"struct main0_out {\n", dialect.indent, "float4 ",
                                CUSTOM_COLOR_OUTPUT_NAME, " [[color(0)]];\n", "};\n\n"});
  out.append("fragment main0_out main0(");
  out.append("FragmentIn in [[stage_in]]");
  if (!uniforms.empty() || !declarations.samplers.empty()) {
    out.append(", ");
  }
  if (!uniforms.empty()) {
    StageText::AppendParts(&out, {"constant ", blockName, "& fb [[buffer(",
                                  std::to_string(dialect.uniformSlots[1]), ")]]"});
    if (!declarations.samplers.empty()) {
      out.append(", ");
    }
  }
  AppendSamplerParameters(&out, declarations.samplers, *names);
  if (inputs.readsDestinationColor) {
    out.append(", float4 tgfx_DstColor [[color(0)]]");
  }
  out.append(") {\n");
  StageText::AppendParts(&out, {dialect.indent, "main0_out out = {};\n"});
  if (inputs.readsDestinationColor) {
    StageText::AppendParts(
        &out, {dialect.indent, "float4 ", CUSTOM_COLOR_OUTPUT_NAME, " = tgfx_DstColor;\n"});
  } else {
    StageText::AppendParts(
        &out, {dialect.indent, "float4 ", CUSTOM_COLOR_OUTPUT_NAME, " = float4(0.0);\n"});
  }
  StageText::AppendInputVaryingLocals(&out, dialect, declarations.varyings, "in");
  AppendUniformLocals(&out, members, uniformSource, dialect);
  out.append(inputs.body);
  StageText::AppendParts(&out, {dialect.indent, "out.", CUSTOM_COLOR_OUTPUT_NAME, " = ",
                                CUSTOM_COLOR_OUTPUT_NAME, ";\n", dialect.indent, "return out;\n"});
  out.append("}\n");
  return out;
}

}  // namespace tgfx
