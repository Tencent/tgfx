///////////////////////////////////////////////////////////////////////////////////////////////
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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/verify/BundleVerifier.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <vector>
#include "cli/verify/SectionSelfCheck.h"

#ifdef TGFX_SHADER_TOOL_HAS_ZLIB
#include "zlib.h"
#endif

namespace tgfx {
namespace {

uint32_t ReadU32(const uint8_t* data, size_t size, size_t offset, bool* ok) {
  if (!*ok || offset > size || size - offset < sizeof(uint32_t)) {
    *ok = false;
    return 0;
  }
  return static_cast<uint32_t>(data[offset]) | (static_cast<uint32_t>(data[offset + 1]) << 8) |
         (static_cast<uint32_t>(data[offset + 2]) << 16) |
         (static_cast<uint32_t>(data[offset + 3]) << 24);
}

uint64_t ReadU64(const uint8_t* data, size_t size, size_t offset, bool* ok) {
  const uint64_t low = ReadU32(data, size, offset, ok);
  const uint64_t high = ReadU32(data, size, offset + sizeof(uint32_t), ok);
  return low | (high << 32);
}

const char* LanguageName(ShaderLibraryLanguage language) {
  switch (language) {
    case ShaderLibraryLanguage::GLSL:
      return "glsl";
    case ShaderLibraryLanguage::MSL:
      return "msl";
    case ShaderLibraryLanguage::HLSL:
      return "hlsl";
    case ShaderLibraryLanguage::WGSL:
      return "wgsl";
    case ShaderLibraryLanguage::SPIRV:
      return "spirv";
  }
  return "unknown";
}

uint64_t BundleDigest(const uint8_t* data, size_t size) {
  uint64_t digest = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET_BASIS;
  const size_t digestEnd = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET + SHADER_LIBRARY_BUNDLE_DIGEST_SIZE;
  for (size_t index = 0; index < size; ++index) {
    if (index >= SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET && index < digestEnd) {
      continue;
    }
    digest ^= static_cast<uint64_t>(data[index]);
    digest *= SHADER_LIBRARY_BUNDLE_DIGEST_PRIME;
  }
  return digest;
}

bool FindString(const uint8_t* pool, size_t poolSize, uint32_t offset, std::string* text) {
  if (offset >= poolSize) {
    return false;
  }
  const auto* begin = pool + offset;
  const auto* terminator =
      static_cast<const uint8_t*>(std::memchr(begin, 0, poolSize - static_cast<size_t>(offset)));
  if (terminator == nullptr) {
    return false;
  }
  text->assign(reinterpret_cast<const char*>(begin), static_cast<size_t>(terminator - begin));
  return true;
}

std::string JoinNames(uint32_t mask) {
  std::string joined = {};
  for (uint32_t i = 1; i <= static_cast<uint32_t>(ShaderLibraryLanguage::SPIRV); ++i) {
    auto lang = static_cast<ShaderLibraryLanguage>(i);
    if (!(mask & ShaderLibraryLanguageMask(lang))) continue;
    auto name = LanguageName(lang);
    if (!joined.empty()) {
      joined += ", ";
    }
    joined += name;
  }
  return joined;
}

std::string JsonString(const std::string& text) {
  std::string out = "\"";
  for (const char character : text) {
    switch (character) {
      case '"':
        out += "\\\"";
        break;
      case '\\':
        out += "\\\\";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        out += character;
        break;
    }
  }
  out += "\"";
  return out;
}

bool VerifyInnerBundle(const uint8_t* data, size_t size, size_t baseOffset, BundleReport* report,
                       std::string* error) {
  if (size < SHADER_LIBRARY_BUNDLE_HEADER_SIZE) {
    *error = "the inner bundle is shorter than its header";
    return false;
  }
  if (std::memcmp(data, SHADER_LIBRARY_BUNDLE_MAGIC, sizeof(SHADER_LIBRARY_BUNDLE_MAGIC) - 1) !=
      0) {
    *error = "the inner bundle magic does not match";
    return false;
  }
  bool ok = true;
  const uint32_t version = ReadU32(data, size, 8, &ok);
  const uint32_t headerSize = ReadU32(data, size, 12, &ok);
  const uint32_t sectionCount = ReadU32(data, size, 16, &ok);
  const uint32_t languageMask = ReadU32(data, size, 20, &ok);
  const uint64_t storedDigest = ReadU64(data, size, SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET, &ok);
  if (!ok || version != SHADER_LIBRARY_BUNDLE_VERSION ||
      headerSize != SHADER_LIBRARY_BUNDLE_HEADER_SIZE || sectionCount == 0 ||
      sectionCount > (size - headerSize) / SHADER_LIBRARY_BUNDLE_SECTION_SIZE) {
    *error = "the inner bundle header is unsupported or truncated";
    return false;
  }
  if (BundleDigest(data, size) != storedDigest) {
    *error = "the inner bundle digest does not match its content";
    return false;
  }

  uint32_t sectionMask = 0;

  report->version = version;
  report->languageMask = languageMask;
  report->digest = storedDigest;
  for (uint32_t sectionIndex = 0; sectionIndex < sectionCount; ++sectionIndex) {
    const size_t sectionOffset = headerSize + sectionIndex * SHADER_LIBRARY_BUNDLE_SECTION_SIZE;
    const uint32_t languageValue = ReadU32(data, size, sectionOffset, &ok);
    const uint32_t functionCount = ReadU32(data, size, sectionOffset + 4, &ok);
    const uint32_t entryOffset = ReadU32(data, size, sectionOffset + 8, &ok);
    const uint32_t poolOffset = ReadU32(data, size, sectionOffset + 12, &ok);
    const uint32_t poolSize = ReadU32(data, size, sectionOffset + 16, &ok);
    const uint32_t reserved = ReadU32(data, size, sectionOffset + 20, &ok);
    const auto language = static_cast<ShaderLibraryLanguage>(languageValue);
    const uint32_t languageBit = ShaderLibraryLanguageMask(language);
    if (!ok || languageBit == 0 || reserved != 0 || (sectionMask & languageBit) != 0) {
      *error = "the inner bundle carries an invalid, repeated or reserved section field";
      return false;
    }
    if (entryOffset > size ||
        functionCount > (size - entryOffset) / SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE ||
        poolOffset > size || poolSize > size - poolOffset) {
      *error = "an inner bundle section table or pool is outside the bundle";
      return false;
    }
    sectionMask |= languageBit;

    const uint8_t* pool = data + poolOffset;
    SectionDependencies dependencies = {};
    for (uint32_t functionIndex = 0; functionIndex < functionCount; ++functionIndex) {
      const size_t entry = entryOffset + functionIndex * SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE;
      const uint32_t nameOffset = ReadU32(data, size, entry, &ok);
      const uint32_t sourceOffset = ReadU32(data, size, entry + 4, &ok);
      const uint32_t sourceSize = ReadU32(data, size, entry + 8, &ok);
      const uint32_t requiresOffset = ReadU32(data, size, entry + 12, &ok);
      if (!ok || sourceOffset > poolSize || sourceSize > poolSize - sourceOffset) {
        *error = "an inner bundle function source is outside its pool";
        return false;
      }
      if (language == ShaderLibraryLanguage::SPIRV) {
        if ((baseOffset + poolOffset + sourceOffset) % sizeof(uint32_t) != 0) {
          *error = "an inner bundle SPIR-V module is not word aligned";
          return false;
        }
        // A module needs the five-word header followed by at least one instruction.
        if (sourceSize % sizeof(uint32_t) != 0 || sourceSize <= 5 * sizeof(uint32_t)) {
          *error = "an inner bundle SPIR-V module has an invalid size";
          return false;
        }
        if (ReadU32(pool, poolSize, sourceOffset, &ok) != 0x07230203u) {
          *error = "an inner bundle SPIR-V module has invalid magic";
          return false;
        }
      } else if (sourceSize == 0) {
        *error = "an inner bundle text function is empty";
        return false;
      }
      std::string name = {};
      std::string requires = {};
      if (!FindString(pool, poolSize, nameOffset, &name) ||
          !FindString(pool, poolSize, requiresOffset, &requires) || name.empty() ||
          !dependencies.emplace(name, SplitRequires(requires)).second) {
        *error = "an inner bundle function name or requirement is invalid or repeated";
        return false;
      }
    }
    SectionSelfCheckIssue issue = {};
    if (language != ShaderLibraryLanguage::SPIRV && !CheckDependencies(dependencies, &issue)) {
      *error = "invalid dependencies for " + issue.entry + ": " + issue.detail;
      return false;
    }
    report->sections.push_back(
        {language, functionCount,
         static_cast<uint64_t>(functionCount) * SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE, poolSize});
  }
  if (sectionMask != languageMask) {
    *error = "the inner bundle language mask disagrees with its sections";
    return false;
  }
  return true;
}

}  // namespace

uint32_t LanguageBit(const std::string& name) {
  for (uint32_t i = 1; i <= static_cast<uint32_t>(ShaderLibraryLanguage::SPIRV); ++i) {
    auto lang = static_cast<ShaderLibraryLanguage>(i);
    if (name == LanguageName(lang)) return ShaderLibraryLanguageMask(lang);
  }
  return 0;
}

bool VerifyShaderLibraryBundle(const std::string& path, uint32_t expectedLanguages,
                               BundleReport* report, std::string* error) {
  if (report == nullptr || error == nullptr) {
    return false;
  }
  *report = {};
  report->path = path;
  std::error_code fileError;
  const auto fileSize = std::filesystem::file_size(path, fileError);
  if (fileError) {
    *error = "cannot read " + path + ": " + fileError.message();
    return false;
  }
  if (fileSize >
      SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE + SHADER_LIBRARY_CONTAINER_HEADER_SIZE) {
    *error = "the container file is beyond the format's size ceiling";
    return false;
  }
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    *error = "cannot open " + path;
    return false;
  }
  const std::string contents((std::istreambuf_iterator<char>(file)),
                             std::istreambuf_iterator<char>());
  const auto* data = reinterpret_cast<const uint8_t*>(contents.data());
  const size_t size = contents.size();
  if (size < SHADER_LIBRARY_CONTAINER_HEADER_SIZE ||
      std::memcmp(data, SHADER_LIBRARY_CONTAINER_MAGIC,
                  sizeof(SHADER_LIBRARY_CONTAINER_MAGIC) - 1) != 0) {
    *error = "the container header is truncated or its magic does not match";
    return false;
  }
  bool ok = true;
  const uint32_t version = ReadU32(data, size, 8, &ok);
  const uint32_t compressionValue = ReadU32(data, size, 12, &ok);
  const uint32_t storedSize = ReadU32(data, size, 16, &ok);
  const uint32_t uncompressedSize = ReadU32(data, size, 20, &ok);
  if (!ok || version != SHADER_LIBRARY_CONTAINER_VERSION ||
      storedSize != size - SHADER_LIBRARY_CONTAINER_HEADER_SIZE || uncompressedSize == 0) {
    *error = "the container header is unsupported or its sizes are inconsistent";
    return false;
  }
  if (uncompressedSize > SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE) {
    *error = "the container uncompressed size is beyond the format ceiling";
    return false;
  }

  const uint8_t* inner = data + SHADER_LIBRARY_CONTAINER_HEADER_SIZE;
  size_t innerSize = uncompressedSize;
  size_t innerBaseOffset = SHADER_LIBRARY_CONTAINER_HEADER_SIZE;
  std::vector<uint32_t> ownedData = {};
  if (compressionValue == static_cast<uint32_t>(ShaderLibraryCompression::None)) {
    if (storedSize != uncompressedSize) {
      *error = "the raw container sizes disagree";
      return false;
    }
  } else if (compressionValue == static_cast<uint32_t>(ShaderLibraryCompression::Zlib)) {
#ifndef TGFX_SHADER_TOOL_HAS_ZLIB
    *error = "the container uses zlib, but this tool was built without it";
    return false;
#else
    ownedData.resize((static_cast<size_t>(uncompressedSize) + sizeof(uint32_t) - 1) /
                     sizeof(uint32_t));
    z_stream stream = {};
    if (inflateInit(&stream) != Z_OK) {
      *error = "the verifier could not initialize zlib";
      return false;
    }
    stream.next_in = const_cast<Bytef*>(inner);
    stream.avail_in = storedSize;
    stream.next_out = reinterpret_cast<Bytef*>(ownedData.data());
    stream.avail_out = uncompressedSize;
    const auto result = inflate(&stream, Z_FINISH);
    const bool complete =
        result == Z_STREAM_END && stream.avail_in == 0 && stream.total_out == uncompressedSize;
    inflateEnd(&stream);
    if (!complete) {
      *error = "the zlib container payload is corrupt, incomplete or carries trailing bytes";
      return false;
    }
    inner = reinterpret_cast<const uint8_t*>(ownedData.data());
    innerBaseOffset = 0;
#endif
  } else {
    *error = "the container carries an unknown compression";
    return false;
  }

  report->containerBytes = size;
  report->storedBytes = storedSize;
  report->uncompressedBytes = uncompressedSize;
  report->compression = static_cast<ShaderLibraryCompression>(compressionValue);
  if (!VerifyInnerBundle(inner, innerSize, innerBaseOffset, report, error)) {
    return false;
  }

  if (expectedLanguages && expectedLanguages != report->languageMask) {
    *error = "expected languages [" + JoinNames(expectedLanguages) + "] but the bundle carries [" +
             JoinNames(report->languageMask) + "]";
    return false;
  }
  return true;
}

std::string BundleReportText(const BundleReport& report) {
  std::ostringstream out = {};
  out << report.path << ": container=" << report.containerBytes << " bytes ("
      << (report.compression == ShaderLibraryCompression::Zlib ? "zlib" : "none")
      << "), inner=" << report.uncompressedBytes << " bytes, version " << report.version << "\n";
  for (const auto& section : report.sections) {
    out << "  " << LanguageName(section.language) << " functions=" << section.functionCount
        << " entries=" << section.entryBytes << " pool=" << section.poolBytes << "\n";
  }
  return out.str();
}

std::string BundleReportJSON(const BundleReport& report) {
  std::ostringstream out = {};
  out << "{\n";
  out << "  \"path\": " << JsonString(report.path) << ",\n";
  out << "  \"containerBytes\": " << report.containerBytes << ",\n";
  out << "  \"containerCompression\": "
      << (report.compression == ShaderLibraryCompression::Zlib ? "\"zlib\"" : "\"none\"") << ",\n";
  out << "  \"containerStoredBytes\": " << report.storedBytes << ",\n";
  out << "  \"containerUncompressedBytes\": " << report.uncompressedBytes << ",\n";
  out << "  \"version\": " << report.version << ",\n";
  out << "  \"languageMask\": " << report.languageMask << ",\n";
  out << "  \"digest\": " << report.digest << ",\n";
  out << "  \"sections\": [";
  for (size_t index = 0; index < report.sections.size(); ++index) {
    const auto& section = report.sections[index];
    out << (index == 0 ? "\n" : ",\n");
    out << "    {\"language\": " << JsonString(LanguageName(section.language))
        << ", \"functionCount\": " << section.functionCount
        << ", \"entryBytes\": " << section.entryBytes << ", \"poolBytes\": " << section.poolBytes
        << "}";
  }
  out << (report.sections.empty() ? "]\n" : "\n  ]\n");
  out << "}\n";
  return out.str();
}

}  // namespace tgfx
