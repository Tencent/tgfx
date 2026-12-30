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

#include "gpu/shaders/ShaderLibraryBundle.h"
#include <cstdlib>
#include <cstring>
#include "core/utils/Log.h"
#include "gpu/ir/OperatorManifest.h"
#include "gpu/ir/ProgramIR.h"

#ifdef TGFX_USE_ZLIB
#include "zlib.h"
#endif

namespace tgfx {
extern const uint8_t* GetEmbeddedShaderLibraryBundle(size_t* size);

namespace {

uint32_t ReadU32(const uint8_t* data, size_t size, size_t offset, bool* ok) {
  if (!*ok || offset > size || size - offset < sizeof(uint32_t)) {
    *ok = false;
    return 0;
  }
  const uint8_t* bytes = data + offset;
  return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
         (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

uint64_t ReadU64(const uint8_t* data, size_t size, size_t offset, bool* ok) {
  if (!*ok || offset > size || size - offset < sizeof(uint64_t)) {
    *ok = false;
    return 0;
  }
  const uint64_t low = ReadU32(data, size, offset, ok);
  const uint64_t high = ReadU32(data, size, offset + sizeof(uint32_t), ok);
  return low | (high << 32);
}

bool IsKnownLanguage(uint32_t value) {
  return value == static_cast<uint32_t>(ShaderLibraryLanguage::GLSL) ||
         value == static_cast<uint32_t>(ShaderLibraryLanguage::MSL) ||
         value == static_cast<uint32_t>(ShaderLibraryLanguage::HLSL) ||
         value == static_cast<uint32_t>(ShaderLibraryLanguage::WGSL) ||
         value == static_cast<uint32_t>(ShaderLibraryLanguage::SPIRV);
}

const char* LanguageName(ShaderLibraryLanguage language) {
  switch (language) {
    case ShaderLibraryLanguage::GLSL:
      return "GLSL";
    case ShaderLibraryLanguage::MSL:
      return "MSL";
    case ShaderLibraryLanguage::HLSL:
      return "HLSL";
    case ShaderLibraryLanguage::WGSL:
      return "WGSL";
    case ShaderLibraryLanguage::SPIRV:
      return "SPIRV";
  }
  return "unknown";
}

const char* FindString(const uint8_t* data, size_t poolBegin, size_t poolSize, uint32_t offset,
                       bool* ok) {
  if (!*ok || offset >= poolSize) {
    *ok = false;
    return nullptr;
  }
  const size_t begin = poolBegin + offset;
  const void* terminator = std::memchr(data + begin, 0, poolSize - offset);
  if (terminator == nullptr) {
    *ok = false;
    return nullptr;
  }
  return reinterpret_cast<const char*>(data + begin);
}

bool SupportsOperator(ShaderLibraryLanguage language, const OperatorDesc& desc) {
  if (language == ShaderLibraryLanguage::GLSL) return true;
  for (const auto& param : desc.params) {
    if (param.type == SLType::Texture2DRectSampler || param.type == SLType::TextureExternalSampler)
      return false;
  }
  return true;
}
}  // namespace

ShaderLibraryBundle ShaderLibraryBundle::CreateEmbedded() {
  size_t size = 0;
  const uint8_t* data = GetEmbeddedShaderLibraryBundle(&size);
  ShaderLibraryBundle bundle(data, size, true);
  for (const auto& section : bundle._sections) {
    if (section.language == ShaderLibraryLanguage::SPIRV) continue;
    for (size_t i = 0; i < OperatorCount(); ++i) {
      if (section.roots[i] != UINT32_MAX) continue;
      const auto* desc = OperatorAt(i);
      if (SupportsOperator(section.language, *desc)) {
        LOGE("ShaderLibraryBundle: missing %s operator %s", LanguageName(section.language),
             desc->debugName);
        bundle._status = Status::InvalidCatalog;
        bundle._sections.clear();
        return bundle;
      }
    }
  }
  return bundle;
}

ShaderLibraryBundle::ShaderLibraryBundle(const uint8_t* data, size_t size, bool requireContainer) {
  if (data == nullptr || size == 0) {
    _status = Status::Missing;
    return;
  }
  const bool hasContainer = size >= sizeof(SHADER_LIBRARY_CONTAINER_MAGIC) - 1 &&
                            std::memcmp(data, SHADER_LIBRARY_CONTAINER_MAGIC,
                                        sizeof(SHADER_LIBRARY_CONTAINER_MAGIC) - 1) == 0;
  if (!hasContainer && requireContainer) {
    _status =
        size < sizeof(SHADER_LIBRARY_CONTAINER_MAGIC) - 1 ? Status::Truncated : Status::BadMagic;
    return;
  }
  if (hasContainer) {
    // Only the magic and version are shared with future container layouts.
    bool containerOK = true;
    const uint32_t version = ReadU32(data, size, 8, &containerOK);
    if (!containerOK) {
      _status = Status::Truncated;
      return;
    }
    if (version != SHADER_LIBRARY_CONTAINER_VERSION) {
      _status = Status::VersionMismatch;
      return;
    }
    const uint32_t compressionValue = ReadU32(data, size, 12, &containerOK);
    const uint32_t storedSize = ReadU32(data, size, 16, &containerOK);
    const uint32_t uncompressedSize = ReadU32(data, size, 20, &containerOK);
    if (!containerOK || storedSize != size - SHADER_LIBRARY_CONTAINER_HEADER_SIZE ||
        uncompressedSize == 0) {
      _status = Status::Truncated;
      return;
    }
    if (uncompressedSize > SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE) {
      _status = Status::UncompressedSizeTooLarge;
      return;
    }
    const uint8_t* payload = data + SHADER_LIBRARY_CONTAINER_HEADER_SIZE;
    if (compressionValue == static_cast<uint32_t>(ShaderLibraryCompression::None)) {
      if (storedSize != uncompressedSize) {
        _status = Status::Truncated;
        return;
      }
      data = payload;
      size = uncompressedSize;
    } else if (compressionValue == static_cast<uint32_t>(ShaderLibraryCompression::Zlib)) {
#ifndef TGFX_USE_ZLIB
      _status = Status::CompressionUnsupported;
      return;
#else
      _ownedData.resize((static_cast<size_t>(uncompressedSize) + sizeof(uint32_t) - 1) /
                        sizeof(uint32_t));
      auto* output = reinterpret_cast<Bytef*>(_ownedData.data());
      z_stream stream = {};
      if (inflateInit(&stream) != Z_OK) {
        _ownedData.clear();
        _status = Status::CompressionFailed;
        return;
      }
      stream.next_in = const_cast<Bytef*>(payload);
      stream.avail_in = storedSize;
      stream.next_out = output;
      stream.avail_out = uncompressedSize;
      const auto result = inflate(&stream, Z_FINISH);
      const bool complete =
          result == Z_STREAM_END && stream.avail_in == 0 && stream.total_out == uncompressedSize;
      inflateEnd(&stream);
      if (!complete) {
        _ownedData.clear();
        _status = Status::CompressionFailed;
        return;
      }
      data = reinterpret_cast<const uint8_t*>(_ownedData.data());
      size = uncompressedSize;
#endif
    } else {
      _status = Status::CompressionUnsupported;
      return;
    }
  }
  // The SPIR-V section is read as uint32_t words in place. The generated array is declared
  // alignas(4), so a base that is not word aligned means the generator lost that guarantee; the
  // route reads those words in every build, so the check answers in release too.
  if (reinterpret_cast<uintptr_t>(data) % sizeof(uint32_t) != 0) {
    _status = Status::BadAlignment;
    return;
  }
  if (size < SHADER_LIBRARY_BUNDLE_HEADER_SIZE) {
    _status = Status::Truncated;
    return;
  }
  if (std::memcmp(data, SHADER_LIBRARY_BUNDLE_MAGIC, sizeof(SHADER_LIBRARY_BUNDLE_MAGIC) - 1) !=
      0) {
    _status = Status::BadMagic;
    return;
  }
  bool ok = true;
  const uint32_t version = ReadU32(data, size, 8, &ok);
  if (!ok) {
    _status = Status::Truncated;
    return;
  }
  if (version != SHADER_LIBRARY_BUNDLE_VERSION) {
    _status = Status::VersionMismatch;
    return;
  }
  const uint32_t headerSize = ReadU32(data, size, 12, &ok);
  const uint32_t sectionCount = ReadU32(data, size, 16, &ok);
  const uint32_t languageMask = ReadU32(data, size, 20, &ok);
  const uint64_t sourceHash = ReadU64(data, size, SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET, &ok);
  if (!ok || headerSize != SHADER_LIBRARY_BUNDLE_HEADER_SIZE || sectionCount == 0 ||
      sectionCount > (size - headerSize) / SHADER_LIBRARY_BUNDLE_SECTION_SIZE ||
      languageMask == 0) {
    _status = Status::Truncated;
    return;
  }
  // The digest covers everything but its own eight bytes. A copy that drifted from the generated
  // file — a half-finished incremental build, an edited embedded array — is refused here instead
  // of serving shaders that no longer match the source it claims to be.
  uint64_t digest = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET_BASIS;
  const size_t digestEnd = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET + SHADER_LIBRARY_BUNDLE_DIGEST_SIZE;
  for (size_t index = 0; index < size; ++index) {
    if (index >= SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET && index < digestEnd) {
      continue;
    }
    digest ^= static_cast<uint64_t>(data[index]);
    digest *= SHADER_LIBRARY_BUNDLE_DIGEST_PRIME;
  }
  if (digest != sourceHash) {
    _status = Status::DigestMismatch;
    return;
  }
  size_t sectionOffset = headerSize;
  uint32_t sectionMask = 0;
#ifdef TGFX_USE_VULKAN
  OperatorBundle modules;
#endif
  size_t moduleCount = 0;
  for (uint32_t sectionIndex = 0; sectionIndex < sectionCount; ++sectionIndex) {
    const uint32_t languageValue = ReadU32(data, size, sectionOffset, &ok);
    const uint32_t functionCount = ReadU32(data, size, sectionOffset + 4, &ok);
    const uint32_t entryOffset = ReadU32(data, size, sectionOffset + 8, &ok);
    const uint32_t poolOffset = ReadU32(data, size, sectionOffset + 12, &ok);
    const uint32_t poolSize = ReadU32(data, size, sectionOffset + 16, &ok);
    const uint32_t reserved = ReadU32(data, size, sectionOffset + 20, &ok);
    if (!ok || !IsKnownLanguage(languageValue) || entryOffset > size ||
        functionCount > (size - entryOffset) / SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE ||
        poolOffset > size || poolSize > size - poolOffset) {
      _sections.clear();
      _status = Status::Truncated;
      return;
    }
    if (reserved != 0) {
      _sections.clear();
      _status = Status::InvalidCatalog;
      return;
    }
    const auto language = static_cast<ShaderLibraryLanguage>(languageValue);
    const auto languageBit = ShaderLibraryLanguageMask(language);
    if (languageBit == 0 || (sectionMask & languageBit) != 0) {
      _sections.clear();
      _status = Status::LanguageMaskMismatch;
      return;
    }
    sectionMask |= languageBit;
    // Only the loader needs a name index. Both text and binary hot paths use manifest IDs.
    NameIndex byName;
    Section section = {};
    section.language = language;
    const bool binary = language == ShaderLibraryLanguage::SPIRV;
    std::vector<std::string_view> dependencies;
    if (binary) {
      // Resolve link symbols once. OpenGL-only signatures have no Vulkan implementation.
      byName.reserve(OperatorCount());
      for (size_t i = 0; i < OperatorCount(); ++i) {
        const auto* desc = OperatorAt(i);
        if (SupportsOperator(language, *desc))
          byName.emplace(desc->linkSymbol, static_cast<uint32_t>(desc->id));
      }
    } else {
      section.functions.reserve(functionCount);
      byName.reserve(functionCount);
      dependencies.reserve(functionCount);
    }
    for (uint32_t functionIndex = 0; functionIndex < functionCount; ++functionIndex) {
      const size_t entryOffsetInBundle =
          static_cast<size_t>(entryOffset) +
          static_cast<size_t>(functionIndex) * SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE;
      const uint32_t nameOffset = ReadU32(data, size, entryOffsetInBundle, &ok);
      const uint32_t sourceOffset = ReadU32(data, size, entryOffsetInBundle + 4, &ok);
      const uint32_t sourceSize = ReadU32(data, size, entryOffsetInBundle + 8, &ok);
      const uint32_t requiresOffset = ReadU32(data, size, entryOffsetInBundle + 12, &ok);
      if (!ok || sourceOffset > poolSize || sourceSize > poolSize - sourceOffset) {
        _sections.clear();
        _status = Status::Truncated;
        return;
      }
      if (section.language == ShaderLibraryLanguage::SPIRV &&
          (static_cast<size_t>(poolOffset) + sourceOffset) % sizeof(uint32_t) != 0) {
        // The Vulkan route hands these bytes to the linker as uint32_t words without copying them;
        // a module that does not start on a word boundary is a bundle the writer broke, not
        // something to copy around.
        LOGE(
            "ShaderLibraryBundle: a SPIR-V module starts %zu bytes into a word (poolOffset=%u, "
            "sourceOffset=%u)",
            (static_cast<size_t>(poolOffset) + sourceOffset) % sizeof(uint32_t), poolOffset,
            sourceOffset);
        DEBUG_ASSERT(false);
        _sections.clear();
        _status = Status::BadAlignment;
        return;
      }
      const char* name = FindString(data, poolOffset, poolSize, nameOffset, &ok);
      const char* requires = FindString(data, poolOffset, poolSize, requiresOffset, &ok);
      if (!ok || name == nullptr || requires == nullptr) {
        _sections.clear();
        _status = Status::Truncated;
        return;
      }
      if (binary) {
        const auto it = byName.find(name);
        const auto* words = reinterpret_cast<const uint32_t*>(data + poolOffset + sourceOffset);
        // Validate every section, including a multi-language bundle on a text backend.
        // Consuming each symbol once rejects duplicate roots without building a module index.
        bool valid = it != byName.end() && sourceSize % sizeof(uint32_t) == 0 &&
                     sourceSize > 5 * sizeof(uint32_t) && words[0] == 0x07230203u;
#ifdef TGFX_USE_VULKAN
        if (valid) {
          valid = modules.Add(static_cast<OperatorID>(it->second),
                              {words, sourceSize / sizeof(uint32_t)});
        }
#endif
        if (!valid) {
          _sections.clear();
          _status = Status::InvalidCatalog;
          return;
        }
        byName.erase(it);
        ++moduleCount;
        continue;
      }
      Function function = {};
      if (!*name || sourceSize == 0 || !byName.emplace(name, functionIndex).second) {
        _sections.clear();
        _status = Status::InvalidCatalog;
        return;
      }
      function.source = std::string_view(
          reinterpret_cast<const char*>(data + poolOffset + sourceOffset), sourceSize);
      dependencies.emplace_back(requires);
      section.functions.push_back(std::move(function));
    }
    if (binary && !byName.empty()) {
      LOGE("ShaderLibraryBundle: missing SPIR-V module for %s", byName.begin()->first.data());
      _sections.clear();
      _status = Status::InvalidCatalog;
      return;
    }
    if (!binary && !section.link(byName, dependencies)) {
      _sections.clear();
      _status = Status::InvalidCatalog;
      return;
    }
    _sections.push_back(std::move(section));
    sectionOffset += SHADER_LIBRARY_BUNDLE_SECTION_SIZE;
  }
  if (sectionMask != languageMask) {
    _sections.clear();
    _status = Status::LanguageMaskMismatch;
    return;
  }
#ifdef TGFX_USE_VULKAN
  _modules = std::move(modules);
#endif
  _moduleCount = moduleCount;
  _status = Status::Valid;
}

const ShaderLibraryBundle& ShaderLibraryBundle::Get() {
  static const ShaderLibraryBundle bundle = CreateEmbedded();
  return bundle;
}

const ShaderLibraryBundle::Section* ShaderLibraryBundle::findSection(
    ShaderLibraryLanguage language) const {
  for (const auto& section : _sections) {
    if (section.language == language) {
      return &section;
    }
  }
  return nullptr;
}

bool ShaderLibraryBundle::hasLanguage(ShaderLibraryLanguage language) const {
  return findSection(language) != nullptr;
}

size_t ShaderLibraryBundle::functionCount(ShaderLibraryLanguage language) const {
  const auto* section = findSection(language);
  if (language == ShaderLibraryLanguage::SPIRV) return _moduleCount;
  return section == nullptr ? 0 : section->functions.size();
}

bool ShaderLibraryBundle::ValidateForBackend(ShaderLibraryLanguage required,
                                             const char* backendName) {
  const auto& bundle = Get();
  if (!bundle.valid()) {
    const char* reason = "was not embedded in this build";
    switch (bundle.status()) {
      case ShaderLibraryBundle::Status::BadMagic:
        reason = "does not start with the shader library magic number";
        break;
      case ShaderLibraryBundle::Status::VersionMismatch:
        reason = "carries a format version this build does not read";
        break;
      case ShaderLibraryBundle::Status::Truncated:
        reason = "is truncated or structurally invalid";
        break;
      case ShaderLibraryBundle::Status::DigestMismatch:
        reason = "does not match its own content digest, so it is stale or was edited by hand";
        break;
      case ShaderLibraryBundle::Status::LanguageMaskMismatch:
        reason = "carries a language mask that disagrees with its section table";
        break;
      case ShaderLibraryBundle::Status::InvalidCatalog:
        reason = "has invalid shader symbols, dependencies or operator modules";
        break;
      case ShaderLibraryBundle::Status::BadAlignment:
        reason = "carries a SPIR-V module that does not start on a word boundary";
        break;
      case ShaderLibraryBundle::Status::CompressionUnsupported:
        reason = "requests a compression this build cannot decode";
        break;
      case ShaderLibraryBundle::Status::CompressionFailed:
        reason = "carries a corrupt or incomplete compressed payload";
        break;
      case ShaderLibraryBundle::Status::UncompressedSizeTooLarge:
        reason = "declares an uncompressed payload beyond the format's size ceiling";
        break;
      default:
        break;
    }
    LOGE(
        "ShaderLibraryBundle: the embedded shader library %s, so backend %s has no shaders. It is "
        "generated at build time — rebuild tgfx (target shader_library_bundle).",
        reason, backendName);
    return false;
  }
  if (!bundle.hasLanguage(required)) {
    std::string carried = {};
    for (const auto& section : bundle._sections) {
      if (!carried.empty()) {
        carried += ", ";
      }
      carried += LanguageName(section.language);
    }
    LOGE(
        "ShaderLibraryBundle: backend %s assembles its shaders from the %s section, which the "
        "bundle does not carry (it carries: %s). Rebuild tgfx with the backend enabled (target "
        "shader_library_bundle).",
        backendName, LanguageName(required), carried.c_str());
    return false;
  }
  return true;
}

bool ShaderLibraryBundle::Section::link(const NameIndex& byName,
                                        const std::vector<std::string_view>& dependencies) {
  if (language == ShaderLibraryLanguage::MSL) {
    auto it = byName.find(MSL_ARRAY_SUPPORT);
    if (it != byName.end()) arraySupport = it->second;
  }
  roots.resize(OperatorCount(), UINT32_MAX);
  for (size_t i = 0; i < roots.size(); ++i) {
    const auto* desc = OperatorAt(i);
    auto it = byName.find(desc->linkSymbol);
    if (it != byName.end()) roots[static_cast<size_t>(desc->id)] = it->second;
  }
  edges.reserve(functions.size());
  for (size_t i = 0; i < functions.size(); ++i) {
    auto& fn = functions[i];
    fn.first = edges.size();
    auto csv = dependencies[i];
    while (!csv.empty()) {
      auto comma = csv.find(',');
      auto it = byName.find(csv.substr(0, comma));
      if (it == byName.end()) return false;
      edges.push_back(it->second);
      if (comma == csv.npos) break;
      csv.remove_prefix(comma + 1);
      if (csv.empty()) return false;
    }
    fn.last = edges.size();
  }
  // Validate the entire graph before publishing the section. Assembly then cannot fail mid-root.
  std::vector<uint8_t> state(functions.size());
  for (uint32_t id = 0; id < functions.size(); ++id) {
    if (!visit(id, state)) return false;
  }
  return true;
}

// The depth is bounded by the section's function count: a function already marked on the current
// path is never entered again, and the build-time tool is the only producer of these edges.
bool ShaderLibraryBundle::Section::visit(uint32_t id, std::vector<uint8_t>& state) const {
  if (state[id]) return state[id] == 2;
  state[id] = 1;
  const auto& fn = functions[id];
  for (auto j = fn.first; j < fn.last; ++j) {
    if (!visit(edges[j], state)) return false;
  }
  state[id] = 2;
  return true;
}

void ShaderLibraryBundle::Section::append(uint32_t index, std::vector<uint8_t>& seen,
                                          std::string& out) const {
  if (seen[index]) return;
  seen[index] = 1;
  const auto& fn = functions[index];
  for (auto j = fn.first; j < fn.last; ++j) append(edges[j], seen, out);
  out.append(fn.source);
  out.push_back('\n');
}

bool ShaderLibraryBundle::appendStage(ShaderLibraryLanguage language, const StageIR& stage,
                                      std::string* out) const {
  if (!out) return false;
  if (stage.calls.empty()) return true;
  const auto* section = findSection(language);
  if (!section) return false;
  for (auto index : stage.calls) {
    if (index >= stage.nodes.size()) return false;
    const auto& node = stage.nodes[index];
    if (node.kind != IRNodeKind::Call || node.aux >= section->roots.size() ||
        section->roots[node.aux] == UINT32_MAX)
      return false;
  }
  std::vector<uint8_t> seen(section->functions.size());
  for (auto index : stage.calls) {
    auto root = section->roots[stage.nodes[index].aux];
    if (seen[root]) continue;
    if (!out->empty()) out->push_back('\n');
    section->append(root, seen, *out);
  }
  return true;
}

bool ShaderLibraryBundle::appendMslArraySupport(std::string* out) const {
  const auto* section = findSection(ShaderLibraryLanguage::MSL);
  if (!out || !section || section->arraySupport == UINT32_MAX) return false;
  std::vector<uint8_t> seen(section->functions.size());
  section->append(section->arraySupport, seen, *out);
  return true;
}

}  // namespace tgfx
