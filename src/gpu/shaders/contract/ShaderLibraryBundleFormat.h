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

#include <cstdint>

namespace tgfx {

constexpr char MSL_ARRAY_SUPPORT[] = "__msl_array_support__";

/// The shader library bundle is one file carrying the artifacts of every target language: function
/// sources for the text languages and one linkable module per operator for SPIR-V. A package may
/// keep only the sections its platform needs; the header and section table stay self-contained so
/// a trimmed bundle still parses.
/// Version 2 adds the SPIR-V section (the operator modules the Vulkan stitching route links); a
/// version 1 bundle carries no such section and is refused rather than read through a branch the
/// loader no longer has. Version 3 pads every pool to a word boundary, so the SPIR-V words the
/// loader links in place never start off one.
constexpr uint32_t SHADER_LIBRARY_BUNDLE_VERSION = 3;
constexpr uint32_t SHADER_LIBRARY_BUNDLE_HEADER_SIZE = 32;
constexpr uint32_t SHADER_LIBRARY_BUNDLE_SECTION_SIZE = 24;
constexpr uint32_t SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE = 16;
/// The format identifier only: the version lives in its own header field, so bumping it must not
/// touch the magic.
constexpr char SHADER_LIBRARY_BUNDLE_MAGIC[] = "TGFXSLIB";
/// The content digest: a 64-bit FNV-1a over the whole bundle with these eight bytes left out, so
/// the field covers every section and cannot hash itself. The writer and the reader compute the
/// same range.
constexpr uint32_t SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET = 24;
constexpr uint32_t SHADER_LIBRARY_BUNDLE_DIGEST_SIZE = 8;
constexpr uint64_t SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET_BASIS = 1469598103934665603ull;
constexpr uint64_t SHADER_LIBRARY_BUNDLE_DIGEST_PRIME = 1099511628211ull;

/// The outer container every embedded bundle carries. The v3 bundle above stays byte-for-byte
/// unchanged inside it; the container only says whether the payload is stored raw or as one zlib
/// stream. Keeping the two formats separate lets the loader unwrap once and reuse every v3 check.
constexpr char SHADER_LIBRARY_CONTAINER_MAGIC[] = "TGFXSLBZ";
constexpr uint32_t SHADER_LIBRARY_CONTAINER_VERSION = 1;
constexpr uint32_t SHADER_LIBRARY_CONTAINER_HEADER_SIZE = 24;
/// A hard ceiling for the declared decompressed size. Current bundles are well below 1 MB, so the
/// 16 MB limit leaves an order of magnitude of headroom while keeping a crafted container from
/// turning a small embedded payload into a huge allocation.
constexpr uint32_t SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE = 16u * 1024u * 1024u;

enum class ShaderLibraryCompression : uint32_t {
  None = 0,
  Zlib = 1,
};

/// The output language of one section. The values are part of the file format, so new languages
/// append instead of renumbering. This enumeration is the library-side twin of the public
/// ShaderCodeFormat (include/tgfx/gpu/ShaderModule.h), which also carries the binary formats
/// (METALLIB, DXBC) that have no library section; a new language belongs in both, and
/// SectionLanguageOf() in ShaderLibraryBundle.h checks the pairing at compile time.
enum class ShaderLibraryLanguage : uint32_t {
  GLSL = 1,
  MSL = 2,
  HLSL = 3,
  WGSL = 4,
  SPIRV = 5,
};

constexpr bool IsShaderLibraryLanguage(ShaderLibraryLanguage language) {
  const auto value = static_cast<uint32_t>(language);
  return value >= static_cast<uint32_t>(ShaderLibraryLanguage::GLSL) &&
         value <= static_cast<uint32_t>(ShaderLibraryLanguage::SPIRV);
}

constexpr uint32_t ShaderLibraryLanguageMask(ShaderLibraryLanguage language) {
  return IsShaderLibraryLanguage(language) ? 1u << (static_cast<uint32_t>(language) - 1u) : 0u;
}

}  // namespace tgfx
