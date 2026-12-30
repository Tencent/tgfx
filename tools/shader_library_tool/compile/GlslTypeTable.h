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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include "compile/OperatorABI.h"
#include "gpu/SLType.h"

namespace tgfx {

/// One row of the single GLSL-type table. Four consumers read it: the signature parser maps a
/// spelling to its SLType, the generator writes the enumerator spelling into the manifest, the typed
/// glue generator writes the tag and the C++ parameter type, and the SPIR-V reflection compares the
/// ABI class against it. One row per spelling means a type can no longer be accepted by the parser
/// and mapped wrongly by the reflection.
struct GlslTypeInfo {
  /// The spelling a .glsl signature uses.
  const char* spelling;
  /// The SLType enumerator spelling the generated manifest writes.
  const char* slTypeName;
  SLType type;
  OperatorABIType abi;
  /// The tag the typed glue names for this spelling, or null when no tag carries the type: the
  /// glue generator refuses such a parameter instead of emitting a declaration it cannot spell.
  const char* tagName;
};

constexpr GlslTypeInfo GLSL_TYPE_INFOS[] = {
    // clang-format off
    {"float",              "Float",                  SLType::Float,                  OperatorABIType::Float,        "Float1"},
    {"int",                "Int",                    SLType::Int,                    OperatorABIType::Int,          "Int1"},
    {"vec2",               "Float2",                 SLType::Float2,                 OperatorABIType::Vec2,         "Float2"},
    {"vec3",               "Float3",                 SLType::Float3,                 OperatorABIType::Vec3,         "Float3"},
    {"vec4",               "Float4",                 SLType::Float4,                 OperatorABIType::Vec4,         "Float4"},
    {"ivec2",              "Int2",                   SLType::Int2,                   OperatorABIType::IVec2,        nullptr},
    {"ivec3",              "Int3",                   SLType::Int3,                   OperatorABIType::IVec3,        nullptr},
    {"ivec4",              "Int4",                   SLType::Int4,                   OperatorABIType::IVec4,        nullptr},
    {"mat2",               "Float2x2",               SLType::Float2x2,               OperatorABIType::Mat2,         nullptr},
    {"mat3",               "Float3x3",               SLType::Float3x3,               OperatorABIType::Mat3,         "Float3x3"},
    {"mat3row",            "Float3x3",               SLType::Float3x3,               OperatorABIType::Mat3,         "Float3x3"},
    {"mat4",               "Float4x4",               SLType::Float4x4,               OperatorABIType::Mat4,         "Float4x4"},
    {"sampler2D",          "Texture2DSampler",       SLType::Texture2DSampler,       OperatorABIType::SampledImage, "Texture2D"},
    {"sampler2DRect",      "Texture2DRectSampler",   SLType::Texture2DRectSampler,   OperatorABIType::SampledImage, "Texture2DRect"},
    {"samplerExternalOES", "TextureExternalSampler", SLType::TextureExternalSampler, OperatorABIType::SampledImage, "TextureExternal"},
    // clang-format on
};

/// The row of a spelling, or null when the table does not carry it.
inline const GlslTypeInfo* FindGlslType(const std::string& spelling) {
  for (const auto& info : GLSL_TYPE_INFOS) {
    if (spelling == info.spelling) {
      return &info;
    }
  }
  return nullptr;
}

/// The SLType of one GLSL type spelling, or Void outside the supported set.
inline SLType SLTypeFromName(const std::string& spelling) {
  const auto* info = FindGlslType(spelling);
  return info != nullptr ? info->type : SLType::Void;
}

/// The ABI class of a type. Aliases (mat3row) share their type with the canonical spelling, so the
/// first row that carries the type answers for all of them.
inline OperatorABIType AbiTypeOf(SLType type) {
  for (const auto& info : GLSL_TYPE_INFOS) {
    if (info.type == type) {
      return info.abi;
    }
  }
  return OperatorABIType::Unknown;
}

/// Why a spelling outside the table is still rejected. Non-null for the types a shader author is
/// likely to reach for, so the build says what the backend lacks instead of only "unknown type";
/// null when the spelling is simply not a type.
inline const char* UnsupportedGlslTypeReason(const std::string& spelling) {
  struct UnsupportedType {
    const char* spelling;
    const char* reason;
  };
  constexpr UnsupportedType UNSUPPORTED[] = {
      {"uint", "the Vulkan path has no unsigned integer parameter"},
      {"bool", "the Vulkan path has no boolean parameter"},
      {"sampler3D", "the offline SPIR-V modules declare 2D images only"},
      {"samplerCube", "the offline SPIR-V modules declare 2D images only"},
  };
  for (const auto& entry : UNSUPPORTED) {
    if (spelling == entry.spelling) {
      return entry.reason;
    }
  }
  return nullptr;
}

}  // namespace tgfx
