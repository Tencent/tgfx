////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstring>
#include <map>
#include <set>
#include <string>
#include "gpu/SLType.h"
#include "gpu/ir/ProgramIR.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"

namespace tgfx {

/// The language's spelling of a value type. Null for the types a body cannot declare (samplers,
/// half precision, void): the statement printer treats those as "this program is not printable
/// here" and the stage shells spell them through their own tables.
inline const char* ValueTypeName(ShaderLibraryLanguage language, SLType type) {
  // Rows follow the SLType declaration order and the columns the [GLSL, MSL, WGSL, HLSL] order:
  // a new language appends a column instead of a branch at every call site. The HLSL column
  // matches the MSL spellings and is filled for the reserved D3D12 route.
  constexpr const char* kTypeSpellings[19][4] = {
      {nullptr, nullptr, nullptr, nullptr},  // Void
      {"float", "float", "f32", "float"},
      {"vec2", "float2", "vec2<f32>", "float2"},
      {"vec3", "float3", "vec3<f32>", "float3"},
      {"vec4", "float4", "vec4<f32>", "float4"},
      {"mat2", "float2x2", "mat2x2<f32>", "float2x2"},
      {"mat3", "float3x3", "mat3x3<f32>", "float3x3"},
      {"mat4", "float4x4", "mat4x4<f32>", "float4x4"},
      {nullptr, nullptr, nullptr, nullptr},  // Half: the shells declare it, a body does not
      {nullptr, nullptr, nullptr, nullptr},  // Half2
      {nullptr, nullptr, nullptr, nullptr},  // Half3
      {nullptr, nullptr, nullptr, nullptr},  // Half4
      {"int", "int", "i32", "int"},
      {"ivec2", "int2", "vec2<i32>", "int2"},
      {"ivec3", "int3", "vec3<i32>", "int3"},
      {"ivec4", "int4", "vec4<i32>", "int4"},
      {nullptr, nullptr, nullptr, nullptr},  // Texture2DSampler
      {nullptr, nullptr, nullptr, nullptr},  // TextureExternalSampler
      {nullptr, nullptr, nullptr, nullptr},  // Texture2DRectSampler
  };
  static_assert(static_cast<int>(SLType::Texture2DRectSampler) == 18,
                "the SLType set changed; extend the spelling table and its row comments");
  const auto row = static_cast<size_t>(type);
  if (row >= 19) {
    return nullptr;
  }
  size_t column = 0;
  switch (language) {
    case ShaderLibraryLanguage::MSL:
      column = 1;
      break;
    case ShaderLibraryLanguage::WGSL:
      column = 2;
      break;
    case ShaderLibraryLanguage::HLSL:
      column = 3;
      break;
    default:
      break;
  }
  return kTypeSpellings[row][column];
}

/// The language's spelling of a builtin value: GLSL keeps the builtin's own name, while MSL,
/// WGSL and HLSL read the fragment position from the stage-input struct their printers declare.
inline const char* ValueBuiltinName(ShaderLibraryLanguage language, IRBuiltin builtin) {
  if (builtin != IRBuiltin::FragCoord) {
    return "";
  }
  switch (language) {
    case ShaderLibraryLanguage::GLSL:
      return "gl_FragCoord";
    case ShaderLibraryLanguage::MSL:
    case ShaderLibraryLanguage::WGSL:
      return "in.position";
    case ShaderLibraryLanguage::HLSL:
      // `in` is a parameter modifier in HLSL, so the stage input cannot carry that name: the
      // Direct3D shell names its parameter stage_input instead.
      return "stage_input.position";
    default:
      return "";
  }
}

/// The language's spelling of a type a stage shell declares. The arithmetic types come from the
/// table above; the rows below cover half precision and the sampler textures, which only a shell
/// declares (a body cannot declare them, so ValueTypeName reports null for them).
inline const char* ShellTypeName(ShaderLibraryLanguage language, SLType type) {
  constexpr const char* kShellSpellings[7][4] = {
      {"float", "half", "f32", "half"},
      {"vec2", "half2", "vec2<f32>", "half2"},
      {"vec3", "half3", "vec3<f32>", "half3"},
      {"vec4", "half4", "vec4<f32>", "half4"},
      {"sampler2D", "texture2d<float>", "texture_2d<f32>", "Texture2D<float4>"},
      {"samplerExternalOES", "texture2d<float>", "texture_2d<f32>", "Texture2D<float4>"},
      {"sampler2DRect", "texture2d<float>", "texture_2d<f32>", "Texture2D<float4>"},
  };
  size_t row = 0;
  switch (type) {
    case SLType::Half:
      row = 0;
      break;
    case SLType::Half2:
      row = 1;
      break;
    case SLType::Half3:
      row = 2;
      break;
    case SLType::Half4:
      row = 3;
      break;
    case SLType::Texture2DSampler:
      row = 4;
      break;
    case SLType::TextureExternalSampler:
      row = 5;
      break;
    case SLType::Texture2DRectSampler:
      row = 6;
      break;
    default:
      return ValueTypeName(language, type);
  }
  size_t column = 0;
  switch (language) {
    case ShaderLibraryLanguage::MSL:
      column = 1;
      break;
    case ShaderLibraryLanguage::WGSL:
      column = 2;
      break;
    case ShaderLibraryLanguage::HLSL:
      column = 3;
      break;
    default:
      break;
  }
  return kShellSpellings[row][column];
}

/// The declaration's precision prefix. Only GLSL carries one; MSL's precision is the type itself.
inline const char* ValuePrecisionPrefix(ShaderLibraryLanguage language, Precision precision) {
  if (language != ShaderLibraryLanguage::GLSL) {
    return "";
  }
  switch (precision) {
    case Precision::High:
      return "highp ";
    case Precision::Medium:
      return "mediump ";
    default:
      return "";
  }
}

/// Reads the bundle's list of MSL functions the translator renamed to their Impl form (they take
/// the split texture/sampler pair) and returns the original name keyed to the Impl spelling.
inline std::map<std::string, std::string> LoadMSLImplCallNames() {
  std::map<std::string, std::string> names = {};
  std::set<std::string> emitted = {};
  std::string list = {};
  if (!ShaderLibraryBundle::Get().appendFunction(ShaderLibraryLanguage::MSL, "__msl_samplers__",
                                                 &emitted, &list)) {
    return names;
  }
  size_t start = 0;
  while (start <= list.size()) {
    const auto comma = list.find(',', start);
    const auto entry =
        list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    // The bundle stores each function with a trailing newline, so the last entry arrives with it:
    // a name carrying whitespace would never match the call site's spelling.
    // The bundle stores each function with a trailing newline, so the last entry arrives with it:
    // a name carrying whitespace would never match the call site's spelling.
    const auto first = entry.find_first_not_of(" \t\r\n");
    const auto last = entry.find_last_not_of(" \t\r\n");
    if (first != std::string::npos) {
      const auto name = entry.substr(first, last - first + 1);
      names.emplace(name, name + "Impl");
    }
    if (comma == std::string::npos) {
      break;
    }
    start = comma + 1;
  }
  return names;
}

/// The MSL functions whose call sites name the Impl form. The map is read once per process: the
/// bundle's MSL section is embedded and never changes.
inline const std::map<std::string, std::string>& MSLImplCallNames() {
  static const std::map<std::string, std::string> names = LoadMSLImplCallNames();
  return names;
}

/// The language's spelling of an operator call name. Most symbols keep their GLSL name across
/// the text languages; only the builtins a language spells differently translate here. The HLSL
/// entries are reserved for the D3D12 route and no current consumer reaches them. An MSL
/// function the translator renamed to its Impl form spells that way at the call site.
inline const char* CallSymbolName(ShaderLibraryLanguage language, const char* glslSymbol) {
  if (glslSymbol == nullptr) {
    return nullptr;
  }
  if (language == ShaderLibraryLanguage::MSL) {
    const auto& implNames = MSLImplCallNames();
    const auto found = implNames.find(glslSymbol);
    if (found != implNames.end()) {
      return found->second.c_str();
    }
    return glslSymbol;
  }
  if (language != ShaderLibraryLanguage::HLSL) {
    return glslSymbol;
  }
  // The unambiguous renames only: atan keeps its name because Direct3D shares it for the
  // single-argument form, and mod rides a support shim the HLSL section would define.
  struct BuiltinSpelling {
    const char* glsl;
    const char* hlsl;
  };
  constexpr BuiltinSpelling kHlslBuiltins[] = {
      {"mix", "lerp"},
      {"fract", "frac"},
      {"inversesqrt", "rsqrt"},
  };
  for (const auto& spelling : kHlslBuiltins) {
    if (std::strcmp(glslSymbol, spelling.glsl) == 0) {
      return spelling.hlsl;
    }
  }
  return glslSymbol;
}

/// The call-site arguments one sampler value expands to: GLSL keeps the single combined name
/// while the languages that address the texture and the sampler state as two separate resources
/// spell the pair. The MSL and HLSL entries are reserved: the MSL route still expands the
/// printed text in its printer, and the D3D12 route does not exist yet.
inline std::string SamplerCallArguments(ShaderLibraryLanguage language, const std::string& name) {
  switch (language) {
    case ShaderLibraryLanguage::WGSL:
      return name + ", " + name + "_Sampler";
    case ShaderLibraryLanguage::MSL:
      return name + "_t, " + name + "_s";
    case ShaderLibraryLanguage::HLSL:
      return name + ", " + name + "_sampler";
    default:
      return name;
  }
}

/// Whether the language lacks the scalar-bounds overloads of the GLSL builtin set: a clamp on
/// vector values with scalar bounds must cast the bounds up to the vector type or the call does
/// not compile.
inline bool CastsScalarBoundsToVector(ShaderLibraryLanguage language) {
  return language == ShaderLibraryLanguage::WGSL;
}

}  // namespace tgfx
