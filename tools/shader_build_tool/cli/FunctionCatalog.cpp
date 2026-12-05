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
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include "cli/BuildCommand.h"
#include "core/GlslTypeTable.h"
#include "compile/SPIRVLibrary.h"
#include "compile/StageCompiler.h"
#include "core/ShaderSources.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"

namespace tgfx {
namespace {

struct CatalogEntry {
  std::string name = {};
  /// The file's path relative to the shader directory — the manifest's module source.
  std::string path = {};
  std::string source = {};
  std::vector<std::string>
  requires = {};
  /// The operator name of a `//@op <Name>` annotation; empty for helpers. The stage is a separate
  /// `//@vert` or `//@frag` line, never a suffix of the name line.
  std::string opName = {};
  /// The stage the annotation declares ("vertex" or "fragment").
  std::string opStage = {};
};

// Drops comments and blank lines from a catalog function (the bundle ships into the binary).
// The include guard is a file-level include mechanism, not part of the function's own text: the
// bundle stores the function alone and the assembler dedupes by name, so a file wrapped in an
// #ifndef/#define pair with a trailing #endif contributes only its function. Stripping here
// keeps guards (and their matching, easily mismatched #endif lines) out of every assembled text;
// a file without the wrapper pattern passes through unchanged.
std::string StripIncludeGuard(const std::string& text) {
  std::vector<std::string> lines = {};
  size_t lineStart = 0;
  while (lineStart <= text.size()) {
    size_t lineEnd = text.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = text.size();
    }
    std::string line = text.substr(lineStart, lineEnd - lineStart);
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    lines.push_back(line);
    if (lineEnd == text.size()) {
      break;
    }
    lineStart = lineEnd + 1;
  }
  const auto leadingSpace = [](const std::string& line) {
    size_t at = 0;
    while (at < line.size() && (line[at] == ' ' || line[at] == '\t')) {
      ++at;
    }
    return at;
  };
  const auto directive = [&](const std::string& line, const char* name) -> std::string {
    const size_t at = leadingSpace(line);
    const std::string prefix = std::string("#") + name;
    if (line.compare(at, prefix.size(), prefix) != 0) {
      return {};
    }
    const auto end = line.find_first_not_of(" \t", at + prefix.size());
    if (end == std::string::npos) {
      return {};
    }
    const auto nameEnd = line.find_first_of(" \t", end);
    return line.substr(end, nameEnd == std::string::npos ? std::string::npos : nameEnd - end);
  };
  // The guard: a leading #ifndef NAME directly followed by #define NAME, closed by the file's
  // last #endif.
  size_t guardStart = std::string::npos;
  for (size_t index = 0; index + 1 < lines.size(); ++index) {
    const auto name = directive(lines[index], "ifndef");
    if (!name.empty() && directive(lines[index + 1], "define") == name) {
      guardStart = index;
      break;
    }
  }
  if (guardStart == std::string::npos) {
    return text;
  }
  size_t guardEnd = std::string::npos;
  for (size_t index = lines.size(); index-- > 0;) {
    if (leadingSpace(lines[index]) == lines[index].size()) {
      continue;  // blank tail lines
    }
    if (directive(lines[index], "endif").empty()) {
      return text;  // the file's last directive is not the guard's #endif: not a wrapper
    }
    guardEnd = index;
    break;
  }
  if (guardEnd == std::string::npos || guardEnd <= guardStart + 1) {
    return text;
  }
  lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(guardEnd));
  lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(guardStart),
              lines.begin() + static_cast<std::ptrdiff_t>(guardStart) + 2);
  std::string out = {};
  for (const auto& line : lines) {
    out += line;
    out.push_back('\n');
  }
  return out;
}

std::string CompactFunctionSource(const std::string& text) {
  std::string out = {};
  out.reserve(text.size());
  bool inBlock = false;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    const char next = i + 1 < text.size() ? text[i + 1] : '\0';
    if (inBlock) {
      if (c == '*' && next == '/') {
        inBlock = false;
        ++i;
      }
      continue;
    }
    if (c == '/' && next == '/') {
      while (i + 1 < text.size() && text[i] != '\n') {
        ++i;
      }
      continue;
    }
    if (c == '/' && next == '*') {
      // /*@in*/ is a parameter annotation the signature parser reads, not a comment.
      if (text.compare(i, 7, "/*@in*/") == 0) {
        out += "/*@in*/";
        i += 6;
        continue;
      }
      inBlock = true;
      ++i;
      continue;
    }
    out.push_back(c);
  }
  std::string compact = {};
  compact.reserve(out.size());
  size_t lineStart = 0;
  while (lineStart <= out.size()) {
    size_t lineEnd = out.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = out.size();
    }
    const std::string line = out.substr(lineStart, lineEnd - lineStart);
    if (line.find_first_not_of(" \t\r") != std::string::npos) {
      compact += line;
      compact.push_back('\n');
    }
    if (lineEnd == out.size()) {
      break;
    }
    lineStart = lineEnd + 1;
  }
  return compact;
}

bool IsIdentifierText(const std::string& text) {
  if (text.empty() || (!std::isalpha(static_cast<unsigned char>(text[0])) && text[0] != '_')) {
    return false;
  }
  for (const char c : text) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') {
      return false;
    }
  }
  return true;
}

/// The name of the file's main function, read from its signature: the first top-level line that
/// looks like a definition ("returnType name("), with the annotations, pragmas, comments and
/// preprocessor lines skipped. A struct declaration has no parameter list, so it cannot match.
/// The optional //@function name is only a cross-check against this parse.
std::string ExtractFunctionName(const std::string& source, std::string* error) {
  size_t lineStart = 0;
  while (lineStart <= source.size()) {
    size_t lineEnd = source.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = source.size();
    }
    std::string line = source.substr(lineStart, lineEnd - lineStart);
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    lineStart = lineEnd + 1;
    const auto first = line.find_first_not_of(" \t");
    if (first == std::string::npos) {
      continue;
    }
    line = line.substr(first);
    if (line[0] == '#' || (line.size() > 1 && line[0] == '/' && line[1] == '/')) {
      continue;
    }
    const auto open = line.find('(');
    if (open == std::string::npos) {
      continue;
    }
    const auto headEnd = line.find_last_not_of(" \t", open > 0 ? open - 1 : 0);
    if (headEnd == std::string::npos) {
      continue;
    }
    const std::string head = line.substr(0, headEnd + 1);
    const auto space = head.find_last_of(" \t");
    if (space == std::string::npos || space == 0) {
      *error = "the function definition line has no return type: " + line;
      return {};
    }
    const std::string name = head.substr(space + 1);
    if (!IsIdentifierText(name)) {
      *error = "the function name is not an identifier: " + name;
      return {};
    }
    return name;
  }
  *error = "no function definition found";
  return {};
}

bool ParseAnnotatedFunction(const std::string& text, CatalogEntry* entry, std::string* error) {
  std::string source = {};
  std::string declaredName = {};
  size_t lineStart = 0;
  while (lineStart <= text.size()) {
    size_t lineEnd = text.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = text.size();
    }
    std::string line = text.substr(lineStart, lineEnd - lineStart);
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    const std::string functionTag = "//@function ";
    const std::string opTag = "//@op ";
    if (line.rfind(functionTag, 0) == 0) {
      if (!declaredName.empty()) {
        *error = "a file declares more than one //@function";
        return false;
      }
      const std::string rest = line.substr(functionTag.size());
      const auto space = rest.find(' ');
      declaredName = space != std::string::npos ? rest.substr(0, space) : rest;
    } else if (line.rfind(opTag, 0) == 0) {
      if (!entry->opName.empty()) {
        *error = "a file declares more than one //@op";
        return false;
      }
      const std::string rest = line.substr(opTag.size());
      if (rest.empty() || rest.find(' ') != std::string::npos) {
        *error =
            "the //@op line carries the operator name alone; the stage is its own //@frag or "
            "//@vert line: " +
            line;
        return false;
      }
      entry->opName = rest;
    } else if (line == "//@frag" || line == "//@vert") {
      if (!entry->opStage.empty()) {
        *error = "a file declares the stage twice";
        return false;
      }
      entry->opStage = line == "//@vert" ? "vertex" : "fragment";
    } else if (line.rfind("#pragma tgfx_", 0) == 0) {
      // Build-tool directives (the spec reader marker and its gates): the runtime consumers
      // assemble plain GLSL, so the pragmas stay out of the emitted text.
    } else {
      source += line;
      source.push_back('\n');
    }
    if (lineEnd == text.size()) {
      break;
    }
    lineStart = lineEnd + 1;
  }
  entry->source = CompactFunctionSource(StripIncludeGuard(source));
  if (entry->source.empty()) {
    *error = "the function body is empty";
    return false;
  }
  const std::string parsedName = ExtractFunctionName(entry->source, error);
  if (parsedName.empty()) {
    if (error->empty()) {
      *error = "no function definition found";
    }
    return false;
  }
  if (!declaredName.empty() && declaredName != parsedName) {
    *error = "the //@function name '" + declaredName + "' does not match the signature '" +
             parsedName + "'";
    return false;
  }
  entry->name = parsedName;
  if (!entry->opName.empty() && entry->opStage.empty()) {
    *error = "the operator '" + entry->opName + "' needs a //@frag or //@vert line";
    return false;
  }
  if (entry->opName.empty() && !entry->opStage.empty()) {
    *error = "a //@frag or //@vert line belongs to a //@op operator";
    return false;
  }
  return true;
}

// The parameters of the function's signature, in order, as (type, name).
std::vector<std::pair<std::string, std::string>> SignatureParams(const std::string& source,
                                                                 const std::string& name) {
  std::vector<std::pair<std::string, std::string>> params = {};
  const auto nameAt = source.find(name + "(");
  if (nameAt == std::string::npos) {
    return params;
  }
  const auto open = source.find('(', nameAt);
  const auto close = source.find(')', open);
  if (open == std::string::npos || close == std::string::npos) {
    return params;
  }
  std::string list = source.substr(open + 1, close - open - 1);
  size_t start = 0;
  while (start <= list.size()) {
    size_t end = list.find(',', start);
    if (end == std::string::npos) {
      end = list.size();
    }
    std::string item = list.substr(start, end - start);
    const auto first = item.find_first_not_of(" \t\n");
    const auto last = item.find_last_not_of(" \t\n");
    if (first != std::string::npos) {
      item = item.substr(first, last - first + 1);
      const auto space = item.find_last_of(" \t\n");
      if (space != std::string::npos) {
        std::string name = item.substr(space + 1);
        std::string type = item.substr(0, space);
        // An array parameter: the name may carry the count ("scales[8]") or the type may
        // ("vec4[8]"). Extract the count and normalize both.
        size_t arrayCount = 0;
        const auto nameBracket = name.find('[');
        if (nameBracket != std::string::npos) {
          arrayCount = static_cast<size_t>(std::atoi(name.c_str() + nameBracket + 1));
          name = name.substr(0, nameBracket);
        }
        const auto typeBracket = type.find('[');
        if (typeBracket != std::string::npos && arrayCount == 0) {
          arrayCount = static_cast<size_t>(std::atoi(type.c_str() + typeBracket + 1));
        }
        type = type.substr(0, typeBracket == std::string::npos ? type.size() : typeBracket);
        if (arrayCount > 0) {
          type += "[" + std::to_string(arrayCount) + "]";
        }
        // A trailing /*@in*/ marks a call argument; strip it and remember it as a prefix.
        const auto marker = name.find("/*@in*/");
        if (marker != std::string::npos) {
          name = name.substr(0, marker);
          const auto trim = name.find_last_not_of(" \t");
          name = (trim == std::string::npos) ? "" : name.substr(0, trim + 1);
          type += " /*@in*/";
        }
        params.emplace_back(type, name);
      }
    }
    if (end == list.size()) {
      break;
    }
    start = end + 1;
  }
  return params;
}

}  // namespace

namespace {

bool CollectCatalogEntries(const std::string& shaderDir, std::vector<CatalogEntry>* collected,
                           std::string* error) {
  namespace fs = std::filesystem;
  if (collected == nullptr || error == nullptr) {
    return false;
  }
  const fs::path root = fs::path(shaderDir) / "fn";
  if (!fs::exists(root)) {
    *error = "no fn directory under " + shaderDir;
    return false;
  }
  // The geometry directory carries per-pixel edge-coverage formulas beside the vertex-side
  // layouts the printers append as plain text; only the coverage files join the scan, by name.
  const fs::path geometryRoot = fs::path(shaderDir) / "geometry";
  std::vector<CatalogEntry> entries = {};
  for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator();
       ++it) {
    if (!it->is_regular_file()) {
      continue;
    }
    std::ifstream file(it->path(), std::ios::binary);
    if (!file.is_open()) {
      *error = "cannot read " + it->path().string();
      return false;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    CatalogEntry entry = {};
    entry.path = fs::relative(it->path(), shaderDir).generic_string();
    std::string parseError;
    if (!ParseAnnotatedFunction(buffer.str(), &entry, &parseError)) {
      *error = it->path().string() + ": " + parseError;
      return false;
    }
    for (const auto& existing : entries) {
      if (existing.name == entry.name) {
        *error = "duplicate function " + entry.name + " (" + it->path().string() + ")";
        return false;
      }
    }
    entries.push_back(std::move(entry));
  }
  if (fs::exists(geometryRoot)) {
    for (auto it = fs::directory_iterator(geometryRoot); it != fs::directory_iterator(); ++it) {
      if (!it->is_regular_file() ||
          it->path().filename().string().rfind("_coverage.inc") == std::string::npos) {
        continue;
      }
      std::ifstream file(it->path(), std::ios::binary);
      if (!file.is_open()) {
        *error = "cannot read " + it->path().string();
        return false;
      }
      std::ostringstream buffer;
      buffer << file.rdbuf();
      CatalogEntry entry = {};
      entry.path = fs::relative(it->path(), shaderDir).generic_string();
      std::string parseError;
      if (!ParseAnnotatedFunction(buffer.str(), &entry, &parseError)) {
        *error = it->path().string() + ": " + parseError;
        return false;
      }
      for (const auto& existing : entries) {
        if (existing.name == entry.name) {
          *error = "duplicate function " + entry.name + " (" + it->path().string() + ")";
          return false;
        }
      }
      entries.push_back(std::move(entry));
    }
  }
  if (entries.empty()) {
    *error = "the fn directory declares no functions";
    return false;
  }
  // Dependencies come from the bodies: every identifier followed by '(' that names another
  // catalog function is a call. Declared edges cannot drift because there are none to declare.
  std::set<std::string> names = {};
  for (const auto& entry : entries) {
    names.insert(entry.name);
  }
  for (auto& entry : entries) {
    std::set<std::string> called = {};
    const std::string& body = entry.source;
    for (size_t index = 0; index < body.size();) {
      const unsigned char c = static_cast<unsigned char>(body[index]);
      if (std::isalpha(c) || c == '_') {
        size_t end = index;
        while (end < body.size() &&
               (std::isalnum(static_cast<unsigned char>(body[end])) || body[end] == '_')) {
          ++end;
        }
        const std::string token = body.substr(index, end - index);
        size_t next = end;
        while (next < body.size() && (body[next] == ' ' || body[next] == '\t')) {
          ++next;
        }
        if (next < body.size() && body[next] == '(' && token != entry.name &&
            names.count(token) != 0) {
          called.insert(token);
        }
        index = end;
      } else {
        ++index;
      }
    }
    entry.requires.assign(called.begin(), called.end());
  }
  std::vector<int> state(entries.size(), 0);  // -1 visiting, 1 done
  std::function<bool(size_t)> visit = [&](size_t index) {
    if (state[index] == 1) {
      return true;
    }
    if (state[index] == -1) {
      *error = "requirement cycle through " + entries[index].name;
      return false;
    }
    state[index] = -1;
    for (const auto& required : entries[index].requires) {
      for (size_t other = 0; other < entries.size(); ++other) {
        if (entries[other].name == required && !visit(other)) {
          return false;
        }
      }
    }
    state[index] = 1;
    return true;
  };
  for (size_t index = 0; index < entries.size(); ++index) {
    if (!visit(index)) {
      return false;
    }
  }
  // The file system decides the iteration order, so every consumer downstream (the sections, the
  // support text, the operator signatures) is ordered by name here instead of by directory entry.
  // Without this the same sources produce different bundle bytes on different machines.
  std::sort(
      entries.begin(), entries.end(),
      [](const CatalogEntry& left, const CatalogEntry& right) { return left.name < right.name; });
  *collected = std::move(entries);
  return true;
}

void AppendU32(std::string* out, uint32_t value) {
  out->push_back(static_cast<char>(value & 0xFFu));
  out->push_back(static_cast<char>((value >> 8) & 0xFFu));
  out->push_back(static_cast<char>((value >> 16) & 0xFFu));
  out->push_back(static_cast<char>((value >> 24) & 0xFFu));
}

void AppendU64(std::string* out, uint64_t value) {
  AppendU32(out, static_cast<uint32_t>(value & 0xFFFFFFFFu));
  AppendU32(out, static_cast<uint32_t>(value >> 32));
}

void MixBytes(uint64_t* hash, const char* data, size_t size) {
  for (size_t index = 0; index < size; ++index) {
    *hash ^= static_cast<uint64_t>(static_cast<unsigned char>(data[index]));
    *hash *= SHADER_LIBRARY_BUNDLE_DIGEST_PRIME;
  }
}

// The digest covers every section — all the function tables and all the language pools — with its
// own eight bytes left out. Hashing one pool left the rest of the bundle unverified, and an
// embedded copy that drifted from the generated file went unnoticed.
uint64_t HashBundle(const std::string& bundle) {
  uint64_t hash = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET_BASIS;
  const size_t digestEnd = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET + SHADER_LIBRARY_BUNDLE_DIGEST_SIZE;
  MixBytes(&hash, bundle.data(), SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET);
  MixBytes(&hash, bundle.data() + digestEnd, bundle.size() - digestEnd);
  return hash;
}

std::string RequiresOf(const CatalogEntry& entry) {
  std::string requires = {};
  for (const auto& dependency : entry.requires) {
    if (!requires.empty()) {
      requires.push_back(',');
    }
    requires += dependency;
  }
  return requires;
}

// The GLSL return type of the annotated function, precision qualifiers dropped. Empty when the
// signature before the opening parenthesis carries no type token.
std::string ReturnTypeOf(const std::string& source, const std::string& name) {
  const auto nameAt = source.find(name + "(");
  if (nameAt == std::string::npos) {
    return "";
  }
  const size_t lineStart = source.rfind('\n', nameAt);
  const size_t begin = lineStart == std::string::npos ? 0 : lineStart + 1;
  std::istringstream words(source.substr(begin, nameAt - begin));
  std::string word;
  std::string type;
  while (words >> word) {
    if (word == "highp" || word == "mediump" || word == "lowp") {
      continue;
    }
    type = word;
  }
  return type;
}

// One dummy value for a parameter type; a sampler parameter takes a module-level uniform instead
// of a literal. The catalog is pure GLSL arithmetic over scalars and vectors, so the table is
// closed and an unknown type fails the build.
bool DummyCallArgument(const std::string& typeWithMarker, const std::string& name,
                       std::vector<std::string>* samplerNames, std::vector<std::string>* locals,
                       std::string* argument, std::string* error) {
  std::string raw = typeWithMarker;
  const auto marker = raw.find("/*@in*/");
  if (marker != std::string::npos) {
    raw = raw.substr(0, marker);
  }
  const auto trimEnd = raw.find_last_not_of(" \t");
  if (trimEnd == std::string::npos) {
    *error = name + ": unreadable parameter type";
    return false;
  }
  raw = raw.substr(0, trimEnd + 1);
  // The marker form may leave the parameter name glued to the type ("sampler2D planeY"), and a
  // precision qualifier may precede the type; the type is the first token and the name the last.
  std::string type = raw;
  std::string argumentName = name;
  bool writesOutput = false;
  std::vector<std::string> tokens = {};
  std::istringstream words(raw);
  std::string word;
  while (words >> word) {
    if (word == "highp" || word == "mediump" || word == "lowp") {
      continue;
    }
    if (word == "out" || word == "inout") {
      writesOutput = true;
      continue;
    }
    if (word == "in") {
      continue;
    }
    tokens.push_back(word);
  }
  if (!tokens.empty()) {
    type = tokens.front();
    if (tokens.size() > 1) {
      argumentName = tokens.back();
    }
  }
  size_t arrayCount = 0;
  const auto bracket = type.find('[');
  std::string base = type;
  if (bracket != std::string::npos) {
    arrayCount = static_cast<size_t>(std::atoi(type.c_str() + bracket + 1));
    base = type.substr(0, bracket);
  }
  if (base.rfind("sampler", 0) == 0) {
    samplerNames->push_back(argumentName);
    *argument = argumentName;
    return true;
  }
  std::string scalar;
  if (base == "float" || base == "vec2" || base == "vec3" || base == "vec4" || base == "mat3" ||
      base == "mat4") {
    scalar = base + "(0.0)";
  } else if (base == "int" || base == "ivec2" || base == "ivec3" || base == "ivec4") {
    scalar = base + "(0)";
  } else if (base == "bool") {
    scalar = "false";
  } else if (base == "bvec2" || base == "bvec3" || base == "bvec4") {
    scalar = base + "(false)";
  } else {
    *error = name + ": unsupported parameter type " + base;
    return false;
  }
  std::string value = scalar;
  if (arrayCount > 0) {
    std::string elements = {};
    for (size_t index = 0; index < arrayCount; ++index) {
      if (index > 0) {
        elements += ", ";
      }
      elements += scalar;
    }
    value = base + "[" + std::to_string(arrayCount) + "](" + elements + ")";
  }
  if (writesOutput) {
    // An out parameter needs an lvalue: the dummy main declares one local per such parameter.
    locals->push_back(type + " " + argumentName + " = " + value + ";");
    *argument = argumentName;
    return true;
  }
  *argument = value;
  return true;
}

// The dependency closure of one function, callees before callers.
bool CollectMslOrder(const std::vector<CatalogEntry>& entries, const CatalogEntry& entry,
                     std::set<std::string>* done, std::vector<const CatalogEntry*>* ordered,
                     std::string* error) {
  if (!done->insert(entry.name).second) {
    return true;
  }
  for (const auto& required : entry.requires) {
    for (const auto& other : entries) {
      if (other.name == required && !CollectMslOrder(entries, other, done, ordered, error)) {
        return false;
      }
    }
  }
  ordered->push_back(&entry);
  return true;
}

// One function's whole GLSL module: the dependency closure, the function and a main that calls it,
// so the compiler keeps the function and the translator sees everything it reaches.
std::string BuildMslModuleGLSL(const CatalogEntry& entry,
                               const std::vector<const CatalogEntry*>& ordered,
                               std::string* error) {
  const auto params = SignatureParams(entry.source, entry.name);
  if (params.empty() && entry.source.find(entry.name + "()") == std::string::npos) {
    *error = entry.name + ": the signature is unreadable";
    return "";
  }
  std::vector<std::string> samplers = {};
  std::vector<std::string> locals = {};
  std::string arguments = {};
  for (size_t index = 0; index < params.size(); ++index) {
    std::string argument;
    if (!DummyCallArgument(params[index].first, params[index].second, &samplers, &locals, &argument,
                           error)) {
      return "";
    }
    if (index > 0) {
      arguments += ", ";
    }
    arguments += argument;
  }
  std::string text = "#version 450\n";
  for (size_t index = 0; index < samplers.size(); ++index) {
    text += "layout(set = 2, binding = " + std::to_string(index) + ") uniform sampler2D " +
            samplers[index] + ";\n";
  }
  for (const auto* dependency : ordered) {
    text += dependency->source;
    text += "\n";
  }
  const std::string returnType = ReturnTypeOf(entry.source, entry.name);
  std::string prefix;
  std::string suffix;
  // A struct-returning operator (the multi-result form WGSL needs) has no vec4 spelling, so the
  // wrapper calls it for its side effect on the module and ignores the value. The call keeps the
  // function reachable for the translator; the dummy output stays independent of it.
  bool discardResult = false;
  if (returnType == "float") {
    prefix = "vec4(";
    suffix = ")";
  } else if (returnType == "vec2") {
    prefix = "vec4(";
    suffix = ", 0.0, 0.0)";
  } else if (returnType == "vec3") {
    prefix = "vec4(";
    suffix = ", 0.0)";
  } else if (returnType == "vec4") {
    prefix = "vec4(";
    suffix = ")";
  } else {
    discardResult = true;
  }
  text += "\nlayout(location = 0) out vec4 tgfxDummyOut;\nvoid main() {\n";
  for (const auto& local : locals) {
    text += "  " + local + "\n";
  }
  if (discardResult) {
    text += "  " + entry.name + "(" + arguments + ");\n";
    text += "  tgfxDummyOut = vec4(0.0);\n}\n";
  } else {
    text += "  tgfxDummyOut = " + prefix + entry.name + "(" + arguments + ")" + suffix + ";\n}\n";
  }
  return text;
}

// Removes the metal preamble and the entry point and cuts the rest into top-level blocks. The
// catalog text is plain arithmetic, so what a translated module carries beyond its functions is
// only the support types spirv-cross emitted for them.
bool CollectMslBlocks(const std::string& msl, std::vector<std::string>* blocks,
                      std::string* error) {
  std::string body = {};
  bool skippingStruct = false;
  bool skippingFunction = false;
  int functionDepth = 0;
  size_t lineStart = 0;
  while (lineStart <= msl.size()) {
    size_t lineEnd = msl.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = msl.size();
    }
    const std::string line = msl.substr(lineStart, lineEnd - lineStart);
    const size_t first = line.find_first_not_of(" \t");
    const std::string trimmed = first == std::string::npos ? "" : line.substr(first);
    if (skippingStruct) {
      if (trimmed.find("};") != std::string::npos) {
        skippingStruct = false;
      }
    } else if (skippingFunction) {
      for (const char character : line) {
        if (character == '{') {
          ++functionDepth;
        } else if (character == '}') {
          --functionDepth;
          if (functionDepth == 0) {
            skippingFunction = false;
          }
        }
      }
    } else if (trimmed.empty() || trimmed.rfind("#include", 0) == 0 ||
               trimmed.rfind("#pragma", 0) == 0 || trimmed.rfind("using namespace", 0) == 0) {
      // The metal preamble is supplied once by the assembling shader, not per function.
    } else if (trimmed.rfind("struct main0_", 0) == 0 ||
               trimmed.rfind("struct tgfxDummyOut", 0) == 0) {
      if (trimmed.find("};") == std::string::npos) {
        skippingStruct = true;
      }
    } else if ((trimmed.rfind("fragment ", 0) == 0 || trimmed.rfind("vertex ", 0) == 0 ||
                trimmed.rfind("kernel ", 0) == 0) &&
               trimmed.find("main0(") != std::string::npos) {
      // The signature may span lines, so entering the skip is unconditional; the brace count
      // starts at the first '{' the head carries.
      functionDepth = 0;
      bool opened = false;
      for (const char character : line) {
        if (character == '{') {
          ++functionDepth;
          opened = true;
        } else if (character == '}' && opened) {
          --functionDepth;
        }
      }
      skippingFunction = !(opened && functionDepth == 0);
    } else {
      // spirv-cross stamps functions with a clang attribute; the runtime assembles plain
      // declarations, so the attribute is dropped with the rest of the metal preamble.
      std::string kept = line;
      size_t attributeAt = kept.find("__attribute__((");
      while (attributeAt != std::string::npos) {
        const auto close = kept.find("))", attributeAt);
        if (close == std::string::npos) {
          break;
        }
        kept.erase(attributeAt, close + 2 - attributeAt);
        attributeAt = kept.find("__attribute__((", attributeAt);
      }
      body += kept;
      body += '\n';
    }
    if (lineEnd == msl.size()) {
      break;
    }
    lineStart = lineEnd + 1;
  }
  size_t index = 0;
  while (index < body.size()) {
    while (index < body.size() && std::isspace(static_cast<unsigned char>(body[index])) != 0) {
      ++index;
    }
    if (index >= body.size()) {
      break;
    }
    const size_t start = index;
    const size_t open = body.find('{', index);
    const size_t semi = body.find(';', index);
    if (open == std::string::npos && semi == std::string::npos) {
      break;
    }
    if (semi != std::string::npos && (open == std::string::npos || semi < open)) {
      // A top-level declaration without a body is a module-local constant the dummy main used;
      // its names are per-module, so it must not travel into the shared support text.
      index = semi + 1;
      continue;
    }
    int depth = 0;
    size_t end = open;
    for (; end < body.size(); ++end) {
      if (body[end] == '{') {
        ++depth;
      } else if (body[end] == '}') {
        --depth;
        if (depth == 0) {
          ++end;
          break;
        }
      }
    }
    const std::string header = body.substr(start, open - start);
    const bool initializer =
        header.find('=') != std::string::npos && header.find("struct ") == std::string::npos;
    if (initializer ||
        (header.find("struct ") == std::string::npos && header.find('(') == std::string::npos)) {
      // A module-local initializer list is not a definition: it is dropped with its declaration.
      while (end < body.size() && body[end] != ';') {
        ++end;
      }
      index = end < body.size() ? end + 1 : end;
      continue;
    }
    const bool isStruct = header.find("struct ") != std::string::npos;
    if (isStruct && end < body.size() && body[end] == ';') {
      ++end;
    }
    blocks->push_back(body.substr(start, end - start));
    index = end;
  }
  if (blocks->empty()) {
    *error = "the translated module carries no blocks";
    return false;
  }
  return true;
}

// The name a top-level block defines: the identifier before the first parenthesis, or the struct
// name when the block declares a type.
std::string BlockName(const std::string& block) {
  const auto paren = block.find('(');
  if (paren == std::string::npos) {
    std::istringstream words(block);
    std::string word;
    while (words >> word) {
      if (word == "struct") {
        std::string name;
        words >> name;
        return name;
      }
    }
    return "";
  }
  size_t end = paren;
  while (end > 0 && std::isspace(static_cast<unsigned char>(block[end - 1])) != 0) {
    --end;
  }
  size_t begin = end;
  while (begin > 0 && (std::isalnum(static_cast<unsigned char>(block[begin - 1])) != 0 ||
                       block[begin - 1] == '_')) {
    --begin;
  }
  return block.substr(begin, end - begin);
}

// Whether a function takes a sampler type the MSL/HLSL/WGSL sections cannot carry:
// sampler2DRect and samplerExternalOES exist on OpenGL alone. The decision reads the parameter
// list, not the function's name, so a helper that merely ends in "Rect" keeps its module.
bool TakesOpenGLOnlySampler(const CatalogEntry& entry) {
  const auto nameAt = entry.source.find(entry.name + "(");
  if (nameAt == std::string::npos) {
    return false;
  }
  const auto open = entry.source.find('(', nameAt);
  const auto close = entry.source.find(')', open);
  if (open == std::string::npos || close == std::string::npos) {
    return false;
  }
  const auto params = entry.source.substr(open + 1, close - open - 1);
  return params.find("sampler2DRect") != std::string::npos ||
         params.find("samplerExternalOES") != std::string::npos;
}

// The array wrapper MSLPrinter declares every array uniform with. The translator only emits it
// beside a function that takes an array parameter, so the support entry must not depend on such a
// function existing: the entry always starts with this text, and a translated copy of the same
// block is skipped by the duplicate check.
const char* const SPV_UNSAFE_ARRAY_BLOCK = R"MSL(template<typename T, size_t Num>
struct spvUnsafeArray
{
    T elements[Num ? Num : 1];
    thread T& operator [] (size_t pos) thread
    {
        return elements[pos];
    }
    constexpr const thread T& operator [] (size_t pos) const thread
    {
        return elements[pos];
    }
    device T& operator [] (size_t pos) device
    {
        return elements[pos];
    }
    constexpr const device T& operator [] (size_t pos) const device
    {
        return elements[pos];
    }
    constexpr const constant T& operator [] (size_t pos) const constant
    {
        return elements[pos];
    }
    threadgroup T& operator [] (size_t pos) threadgroup
    {
        return elements[pos];
    }
    constexpr const threadgroup T& operator [] (size_t pos) const threadgroup
    {
        return elements[pos];
    }
};)MSL";

// Translates every catalog function to MSL and keys the result by name: each function body stands
// alone so the runtime assembles a shader the same way it assembles GLSL, and the support types the
// translator emitted land in one shared prelude entry.
bool BuildCatalogMsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                     std::map<std::string, std::string>* mslByName, std::set<std::string>* skipped,
                     std::string* support, std::string* error) {
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }
  if (support->empty()) {
    *support += SPV_UNSAFE_ARRAY_BLOCK;
    *support += '\n';
  }
  uint32_t moduleIndex = 0;
  for (const auto& entry : entries) {
    if (TakesOpenGLOnlySampler(entry)) {
      skipped->insert(entry.name);
      continue;
    }
    std::set<std::string> done = {};
    std::vector<const CatalogEntry*> ordered = {};
    if (!CollectMslOrder(entries, entry, &done, &ordered, error)) {
      return false;
    }
    const std::string glsl = BuildMslModuleGLSL(entry, ordered, error);
    if (glsl.empty()) {
      return false;
    }
    const auto& spirv = compiler->compileSpirv(glsl, ShaderStageType::Fragment, "catalog_msl",
                                               moduleIndex++, false);
    if (!spirv.success) {
      *error = "MSL section, " + entry.name + ": GLSL to SPIR-V: " + spirv.error;
      return false;
    }
    const auto& msl = compiler->translateMSL(spirv.spirv, ShaderStageType::Fragment);
    if (!msl.success) {
      *error = "MSL section, " + entry.name + ": SPIR-V to MSL: " + msl.error;
      return false;
    }
    std::vector<std::string> blocks = {};
    if (!CollectMslBlocks(msl.text, &blocks, error)) {
      *error = "MSL section, " + entry.name + ": " + *error;
      return false;
    }
    bool found = false;
    for (const auto& block : blocks) {
      const std::string name = BlockName(block);
      if (catalogNames.find(name) == catalogNames.end()) {
        if (support->find(block) == std::string::npos) {
          *support += block;
          *support += '\n';
        }
        continue;
      }
      if (name == entry.name) {
        found = true;
      }
      mslByName->emplace(name, block);
    }
    if (!found) {
      *error = "MSL section, " + entry.name + ": the translated module lost the function";
      return false;
    }
  }
  for (const auto& name : catalogNames) {
    if (skipped->count(name) != 0) {
      continue;
    }
    if (mslByName->find(name) == mslByName->end()) {
      *error = "MSL section: '" + name + "' was never translated";
      return false;
    }
  }
  // The translator splits a sampler parameter into the texture and the sampler state, so a
  // function that reads a texture would need two arguments at every call site while the GLSL call
  // shape passes one. Each such function is renamed <name>Impl and a macro rejoins the pair.
  constexpr char MSL_TEXTURE_MARKER[] = "texture2d<float>";
  constexpr char MSL_TEXTURE_FAMILY[] = "texture2d";
  std::set<std::string> samplerFunctions = {};
  for (const auto& pair : *mslByName) {
    if (pair.second.find(MSL_TEXTURE_MARKER) != std::string::npos) {
      samplerFunctions.insert(pair.first);
    }
  }
  // The marker is spirv-cross's spelling, not ours. If a translation carries a texture but the
  // marker matched nothing, the translator's output changed shape and every sampler call site
  // would silently keep the single-argument form.
  if (samplerFunctions.empty()) {
    for (const auto& pair : *mslByName) {
      if (pair.second.find(MSL_TEXTURE_FAMILY) != std::string::npos) {
        *error = "MSL section, " + pair.first +
                 ": the translated function declares a texture but is not a sampler function; the "
                 "translator's texture spelling changed";
        return false;
      }
    }
  }
  for (const auto& name : samplerFunctions) {
    const std::string from = name + "(";
    const std::string to = name + "Impl(";
    for (auto& pair : *mslByName) {
      size_t offset = 0;
      while ((offset = pair.second.find(from, offset)) != std::string::npos) {
        // A whole identifier only: a longer name that merely ends with this one is another
        // function, and renaming it would break every call to it.
        const bool wholeWord =
            offset == 0 || (std::isalnum(static_cast<unsigned char>(pair.second[offset - 1])) == 0 &&
                            pair.second[offset - 1] != '_');
        if (!wholeWord) {
          offset += from.size();
          continue;
        }
        pair.second.replace(offset, from.size(), to);
        offset += to.size();
      }
    }
  }
  // The runtime needs the list to spell the call sites: a sampler function's name gains the Impl
  // suffix, and each sampler argument splits into the texture/sampler pair at the call.
  std::string samplerList = {};
  for (const auto& name : samplerFunctions) {
    if (!samplerList.empty()) {
      samplerList += ",";
    }
    samplerList += name;
  }
  mslByName->insert({"__msl_samplers__", samplerList});
  return true;
}

static int BraceDelta(const std::string& line) {
  int delta = 0;
  for (const char character : line) {
    if (character == '{') {
      ++delta;
    } else if (character == '}') {
      --delta;
    }
  }
  return delta;
}

// Cuts the Tint output into top-level blocks: functions go to the caller keyed by name, every other
// top-level declaration (structs, constants, binding variables) joins the shared support list. The
// dummy entry function is dropped.
static bool CollectWgslBlocks(const std::string& wgsl, std::vector<std::string>* functions,
                              std::vector<std::string>* supportBlocks, std::string* error) {
  std::string pendingAttributes = {};
  std::string current = {};
  std::string currentName = {};
  bool collecting = false;
  bool currentIsFunction = false;
  int depth = 0;
  size_t lineStart = 0;
  while (lineStart <= wgsl.size()) {
    size_t lineEnd = wgsl.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = wgsl.size();
    }
    const std::string line = wgsl.substr(lineStart, lineEnd - lineStart);
    const size_t first = line.find_first_not_of(" \t");
    const std::string trimmed = first == std::string::npos ? "" : line.substr(first);
    if (!collecting) {
      if (trimmed.empty() || trimmed.rfind("//", 0) == 0) {
        // Blank lines and comments do not open a block.
      } else if (trimmed[0] == '@' && trimmed.find('{') == std::string::npos &&
                 trimmed.find(';') == std::string::npos) {
        pendingAttributes += line + "\n";
      } else if (trimmed.rfind("fn ", 0) == 0 || trimmed.rfind("struct ", 0) == 0) {
        current = pendingAttributes + line + "\n";
        pendingAttributes.clear();
        collecting = true;
        currentIsFunction = trimmed.rfind("fn ", 0) == 0;
        currentName = BlockName(trimmed);
        depth = BraceDelta(line);
        if (depth == 0) {
          collecting = false;
          if (currentIsFunction) {
            if (currentName.rfind("main", 0) != 0) {
              functions->push_back(current);
            }
          } else {
            supportBlocks->push_back(current);
          }
          current.clear();
          currentName.clear();
        }
      } else if (trimmed.rfind("@group", 0) == 0 || trimmed.rfind("@binding", 0) == 0) {
        // The runtime owns every binding; the library fragments receive their resources as
        // parameters, so the module-level declarations Tint emits are dropped.
      } else {
        if (!pendingAttributes.empty()) {
          supportBlocks->push_back(pendingAttributes);
          pendingAttributes.clear();
        }
        supportBlocks->push_back(line + "\n");
      }
    } else {
      current += line + "\n";
      depth += BraceDelta(line);
      if (depth == 0) {
        collecting = false;
        if (currentIsFunction) {
          if (currentName.rfind("main", 0) != 0) {
            functions->push_back(current);
          }
        } else {
          supportBlocks->push_back(current);
        }
        current.clear();
        currentName.clear();
      }
    }
    if (lineEnd == wgsl.size()) {
      break;
    }
    lineStart = lineEnd + 1;
  }
  if (collecting) {
    *error = "a WGSL block is not terminated";
    return false;
  }
  if (!pendingAttributes.empty()) {
    supportBlocks->push_back(pendingAttributes);
  }
  return true;
}

static bool IsWgslWordChar(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
}

static void ReplaceWgslWord(std::string* text, const std::string& from, const std::string& to) {
  size_t offset = 0;
  while ((offset = text->find(from, offset)) != std::string::npos) {
    const bool leftOk = offset == 0 || !IsWgslWordChar((*text)[offset - 1]);
    const size_t end = offset + from.size();
    const bool rightOk = end >= text->size() || !IsWgslWordChar((*text)[end]);
    if (leftOk && rightOk) {
      text->replace(offset, from.size(), to);
      offset += to.size();
    } else {
      offset = end;
    }
  }
}

// Tint stamps a parameter-type suffix on every function name (WGSL has no overloading), so the
// sliced name no longer matches the catalog name the runtime asks for. The suffix is stripped by
// matching the longest known catalog or dependency name that prefixes it.
static std::string WgslBaseName(const std::string& raw, const std::set<std::string>& known) {
  if (known.count(raw) != 0) {
    return raw;
  }
  const std::string* best = nullptr;
  for (const auto& name : known) {
    if (raw.size() > name.size() && raw.compare(0, name.size(), name) == 0 &&
        raw[name.size()] == '_' && (best == nullptr || name.size() > best->size())) {
      best = &name;
    }
  }
  return best != nullptr ? *best : raw;
}

static void RenameWgslWords(std::string* text, const std::map<std::string, std::string>& renames) {
  for (auto it = renames.rbegin(); it != renames.rend(); ++it) {
    ReplaceWgslWord(text, it->first, it->second);
  }
}

// Tint spells every non-entry parameter as a function pointer. The runtime call sites pass values
// (the GLSL sources declare plain `in` parameters), so the pointer wrapper is removed together
// with its dereference and address-of forms. A function with real `out` parameters cannot be
// repaired this way: the writes would land on the removed copies, so shaders that need more than
// one result return a struct instead.
static bool StripWgslPointers(std::string* text, std::string* error) {
  static const std::regex parameterRegex(R"((\w+)\s*:\s*ptr<function,\s*([^>]+)>)");
  *text = std::regex_replace(*text, parameterRegex, "$1 : $2");
  static const std::regex parenthesizedDereference(R"(\(\*\((\w+)\)\))");
  *text = std::regex_replace(*text, parenthesizedDereference, "($1)");
  static const std::regex dereferenceRegex(R"(\*\((\w+)\))");
  *text = std::regex_replace(*text, dereferenceRegex, "$1");
  std::string stripped;
  for (size_t index = 0; index < text->size(); ++index) {
    const char character = (*text)[index];
    const bool addressOf = character == '&' && (index == 0 || (*text)[index - 1] != '&') &&
                           index + 1 < text->size() &&
                           (std::isalpha(static_cast<unsigned char>((*text)[index + 1])) != 0 ||
                            (*text)[index + 1] == '_' || (*text)[index + 1] == '(');
    if (!addressOf) {
      stripped += character;
    }
  }
  *text = std::move(stripped);
  // The pass is a text rewrite, so it cannot tell an address-of from a bitwise and. The two
  // leftovers below are the forms it is supposed to have removed; seeing either means the
  // translator emitted a shape the rewrite does not cover, and the section would otherwise ship
  // text the runtime cannot compile.
  if (text->find("ptr<") != std::string::npos) {
    *error = "a WGSL parameter still carries the translator's pointer form";
    return false;
  }
  // A dereference can only stand where a value may start; a `*` right after a value is a
  // multiplication and must not be reported.
  for (size_t index = 0; index + 1 < text->size(); ++index) {
    if ((*text)[index] != '*' || (*text)[index + 1] != '(') {
      continue;
    }
    const bool valueBefore =
        index > 0 && (std::isalnum(static_cast<unsigned char>((*text)[index - 1])) != 0 ||
                      (*text)[index - 1] == '_' || (*text)[index - 1] == ')' ||
                      (*text)[index - 1] == ']');
    if (!valueBefore) {
      *error = "a WGSL body still dereferences a translator pointer";
      return false;
    }
  }
  return true;
}

static std::vector<std::string> SplitWgslArguments(const std::string& arguments) {
  std::vector<std::string> result = {};
  std::string current = {};
  int depth = 0;
  for (const char character : arguments) {
    if (character == '(') {
      ++depth;
    } else if (character == ')') {
      --depth;
    }
    if (character == ',' && depth == 0) {
      result.push_back(current);
      current.clear();
    } else {
      current += character;
    }
  }
  if (!current.empty() || !result.empty()) {
    result.push_back(current);
  }
  return result;
}

static std::string TrimWgsl(const std::string& text) {
  const size_t first = text.find_first_not_of(" \t\r\n");
  const size_t last = text.find_last_not_of(" \t\r\n");
  return first == std::string::npos ? "" : text.substr(first, last - first + 1);
}

// WGSL parameters are immutable; the GLSL sources freely assign to their `in` parameters. Each
// value parameter is renamed and copied into a local `var` of the original name, so the body's
// reads and writes keep their spelling.
static void MakeWgslParametersMutable(std::string* block) {
  const size_t functionAt = block->find("fn ");
  if (functionAt == std::string::npos) {
    return;
  }
  const size_t open = block->find('(', functionAt);
  const size_t close = block->find(')', open);
  if (open == std::string::npos || close == std::string::npos) {
    return;
  }
  const auto arguments = SplitWgslArguments(block->substr(open + 1, close - open - 1));
  std::string signature;
  std::string copies;
  for (size_t index = 0; index < arguments.size(); ++index) {
    const std::string argument = TrimWgsl(arguments[index]);
    const size_t colon = argument.find(':');
    if (colon == std::string::npos) {
      signature += argument;
    } else {
      const std::string name = TrimWgsl(argument.substr(0, colon));
      const std::string type = TrimWgsl(argument.substr(colon + 1));
      if (name.empty() || type.find("texture_") != std::string::npos ||
          type.find("sampler") != std::string::npos) {
        signature += argument;
      } else {
        signature += name + "_param : " + type;
        copies += "  var " + name + " = " + name + "_param;\n";
      }
    }
    if (index + 1 < arguments.size()) {
      signature += ", ";
    }
  }
  block->replace(open + 1, close - open - 1, signature);
  if (copies.empty()) {
    return;
  }
  const size_t brace = block->find('{', open + signature.size());
  if (brace == std::string::npos) {
    return;
  }
  block->insert(brace + 1, "\n" + copies);
}

// Cuts a translated module's leftover text into top-level definitions. A declaration without a
// body is a module-local constant the dummy main used: its names are per-module, so it is dropped
// rather than shared. Shared by the HLSL section (the MSL splitter predates it and keeps its own
// copy).
bool SplitTopLevelBlocks(const std::string& body, std::vector<std::string>* blocks,
                         std::string* error) {
  size_t index = 0;
  while (index < body.size()) {
    while (index < body.size() && std::isspace(static_cast<unsigned char>(body[index])) != 0) {
      ++index;
    }
    if (index >= body.size()) {
      break;
    }
    const size_t start = index;
    const size_t open = body.find('{', index);
    const size_t semi = body.find(';', index);
    if (open == std::string::npos && semi == std::string::npos) {
      break;
    }
    if (semi != std::string::npos && (open == std::string::npos || semi < open)) {
      index = semi + 1;
      continue;
    }
    int depth = 0;
    size_t end = open;
    for (; end < body.size(); ++end) {
      if (body[end] == '{') {
        ++depth;
      } else if (body[end] == '}') {
        --depth;
        if (depth == 0) {
          ++end;
          break;
        }
      }
    }
    const std::string header = body.substr(start, open - start);
    const bool initializer =
        header.find('=') != std::string::npos && header.find("struct ") == std::string::npos;
    if (initializer ||
        (header.find("struct ") == std::string::npos && header.find('(') == std::string::npos)) {
      while (end < body.size() && body[end] != ';') {
        ++end;
      }
      index = end < body.size() ? end + 1 : end;
      continue;
    }
    const bool isStruct = header.find("struct ") != std::string::npos;
    if (isStruct && end < body.size() && body[end] == ';') {
      ++end;
    }
    blocks->push_back(body.substr(start, end - start));
    index = end;
  }
  if (blocks->empty()) {
    *error = "the translated module carries no blocks";
    return false;
  }
  return true;
}

// Removes the Direct3D preamble, the entry wrapper and the module-level declarations, then cuts
// the rest into top-level blocks. The functions the catalog declares are the only thing that
// travels: the stage shell supplies the cbuffer, the sampler bindings and main, and the entry
// wrapper's SPIRV_Cross structs would collide with them.
bool CollectHlslBlocks(const std::string& hlsl, std::vector<std::string>* blocks,
                       std::string* error) {
  std::string body = {};
  bool skippingStruct = false;
  bool skippingFunction = false;
  int functionDepth = 0;
  size_t lineStart = 0;
  while (lineStart <= hlsl.size()) {
    size_t lineEnd = hlsl.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = hlsl.size();
    }
    const std::string line = hlsl.substr(lineStart, lineEnd - lineStart);
    const size_t first = line.find_first_not_of(" \t");
    const std::string trimmed = first == std::string::npos ? "" : line.substr(first);
    if (skippingStruct) {
      if (trimmed.find("};") != std::string::npos) {
        skippingStruct = false;
      }
    } else if (skippingFunction) {
      for (const char character : line) {
        if (character == '{') {
          ++functionDepth;
        } else if (character == '}') {
          --functionDepth;
          if (functionDepth == 0) {
            skippingFunction = false;
          }
        }
      }
    } else if (trimmed.empty() || trimmed[0] == '#') {
      // Includes, line markers and pragmas belong to the module the assembler builds.
    } else if (trimmed.rfind("struct SPIRV_Cross_", 0) == 0 ||
               trimmed.rfind("struct spirv_", 0) == 0) {
      if (trimmed.find("};") == std::string::npos) {
        skippingStruct = true;
      }
    } else if (trimmed.find("main(") != std::string::npos) {
      // The entry wrapper (main, frag_main, vert_main): its signature may span lines, so entering
      // the skip is unconditional and the brace count starts at the first '{' the head carries.
      functionDepth = 0;
      bool opened = false;
      for (const char character : line) {
        if (character == '{') {
          ++functionDepth;
          opened = true;
        } else if (character == '}' && opened) {
          --functionDepth;
        }
      }
      skippingFunction = !(opened && functionDepth == 0);
    } else if (trimmed.rfind("static ", 0) == 0 && trimmed.find('(') == std::string::npos) {
      // A module-level constant or resource the dummy main carried: per-module, never shared.
      if (trimmed.find(';') == std::string::npos) {
        skippingStruct = true;
      }
    } else {
      body += line;
      body += '\n';
    }
    if (lineEnd == hlsl.size()) {
      break;
    }
    lineStart = lineEnd + 1;
  }
  return SplitTopLevelBlocks(body, blocks, error);
}

// Translates every catalog function to HLSL, keyed by the name the GLSL source declares. The walk
// is the MSL section's (each function wrapped in a complete shader, compiled and translated), with
// the HLSL writer in place of the MSL one. The skip list is the MSL one: the rect and external
// samplers and the entry-coupled readers have no Direct3D form either.
bool BuildCatalogHlsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                      std::map<std::string, std::string>* hlslByName,
                      std::set<std::string>* skipped, std::string* support, std::string* error) {
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }
  uint32_t moduleIndex = 0;
  for (const auto& entry : entries) {
    if (TakesOpenGLOnlySampler(entry)) {
      skipped->insert(entry.name);
      continue;
    }
    std::set<std::string> done = {};
    std::vector<const CatalogEntry*> ordered = {};
    if (!CollectMslOrder(entries, entry, &done, &ordered, error)) {
      return false;
    }
    const std::string glsl = BuildMslModuleGLSL(entry, ordered, error);
    if (glsl.empty()) {
      return false;
    }
    const auto& spirv = compiler->compileSpirv(glsl, ShaderStageType::Fragment, "catalog_hlsl",
                                               moduleIndex++, false);
    if (!spirv.success) {
      *error = "HLSL section, " + entry.name + ": GLSL to SPIR-V: " + spirv.error;
      return false;
    }
    const auto& hlsl = compiler->translateHLSL(spirv.spirv, ShaderStageType::Fragment);
    if (!hlsl.success) {
      *error = "HLSL section, " + entry.name + ": SPIR-V to HLSL: " + hlsl.error;
      return false;
    }
    std::vector<std::string> blocks = {};
    if (!CollectHlslBlocks(hlsl.text, &blocks, error)) {
      *error = "HLSL section, " + entry.name + ": " + *error;
      return false;
    }
    bool found = false;
    for (const auto& block : blocks) {
      const std::string name = BlockName(block);
      if (catalogNames.find(name) == catalogNames.end()) {
        // A helper the translator emitted for this function alone: the support text carries it
        // once, ahead of every function the assembler pulls.
        if (support->find(block) == std::string::npos) {
          *support += block;
          *support += '\n';
        }
        continue;
      }
      if (name == entry.name) {
        found = true;
      }
      hlslByName->emplace(name, block);
    }
    if (!found) {
      *error = "HLSL section, " + entry.name + ": the translated module lost the function";
      return false;
    }
  }
  for (const auto& name : catalogNames) {
    if (skipped->count(name) != 0) {
      continue;
    }
    if (hlslByName->find(name) == hlslByName->end()) {
      *error = "HLSL section: '" + name + "' was never translated";
      return false;
    }
  }
  return true;
}

bool BuildCatalogWgsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                      std::map<std::string, std::string>* wgslByName,
                      std::set<std::string>* skipped, std::string* support, std::string* error) {
  std::set<std::string> catalogNames = {};
  for (const auto& entry : entries) {
    catalogNames.insert(entry.name);
  }
  std::set<std::string> supportSeen = {};
  uint32_t moduleIndex = 0;
  for (const auto& entry : entries) {
    if (TakesOpenGLOnlySampler(entry)) {
      skipped->insert(entry.name);
      continue;
    }
    std::set<std::string> done = {};
    std::vector<const CatalogEntry*> ordered = {};
    if (!CollectMslOrder(entries, entry, &done, &ordered, error)) {
      return false;
    }
    const std::string glsl = BuildMslModuleGLSL(entry, ordered, error);
    if (glsl.empty()) {
      return false;
    }
    const auto& wgsl =
        compiler->compileWgsl(glsl, ShaderStageType::Fragment, "catalog_wgsl", moduleIndex++);
    if (!wgsl.success) {
      *error = "WGSL section, " + entry.name + ": " + wgsl.error;
      return false;
    }
    std::vector<std::string> functions = {};
    std::vector<std::string> supportBlocks = {};
    if (!CollectWgslBlocks(wgsl.text, &functions, &supportBlocks, error)) {
      *error = "WGSL section, " + entry.name + ": " + *error;
      return false;
    }
    std::set<std::string> knownNames = catalogNames;
    for (const auto* dependency : ordered) {
      knownNames.insert(dependency->name);
    }
    std::map<std::string, std::string> renames = {};
    for (const auto& function : functions) {
      const std::string raw = BlockName(function);
      const std::string base = WgslBaseName(raw, knownNames);
      if (raw != base) {
        renames[raw] = base;
      }
    }
    for (auto& function : functions) {
      RenameWgslWords(&function, renames);
      if (!StripWgslPointers(&function, error)) {
        return false;
      }
      MakeWgslParametersMutable(&function);
    }
    for (auto& block : supportBlocks) {
      RenameWgslWords(&block, renames);
      if (!StripWgslPointers(&block, error)) {
        return false;
      }
      MakeWgslParametersMutable(&block);
    }
    for (const auto& block : supportBlocks) {
      if (supportSeen.insert(block).second) {
        *support += block;
      }
    }
    bool found = false;
    for (const auto& function : functions) {
      const std::string name = BlockName(function);
      if (name.empty()) {
        continue;
      }
      if (catalogNames.find(name) != catalogNames.end()) {
        wgslByName->emplace(name, function);
        if (name == entry.name) {
          found = true;
        }
      } else if (supportSeen.insert(function).second) {
        *support += function;
      }
    }
    if (!found) {
      *error = "WGSL section, " + entry.name + ": the translated module lost the function";
      return false;
    }
  }
  for (const auto& name : catalogNames) {
    if (skipped->count(name) != 0) {
      continue;
    }
    if (wgslByName->find(name) == wgslByName->end()) {
      *error = "WGSL section: '" + name + "' was never translated";
      return false;
    }
  }
  return true;
}

bool DeriveOperatorParams(const CatalogEntry& entry, std::string* returnType,
                          std::vector<OperatorParamInfo>* params, std::string* error) {
  // The signature is parsed here rather than through SignatureParams: that helper's contract
  // (the marker folded into the type tail, the name stripped) serves the dummy-main call
  // builder, and its last-space split mis-splits the real files' trailing-marker spelling
  // ("sampler2D tex /*@in*/" becomes an empty name). The operator pipeline reads the raw
  // parameter list itself: split on commas, strip every marker wherever it sits, split type
  // and name on the first space.
  const auto nameAt = entry.source.find(entry.name + "(");
  const auto open = entry.source.find('(', nameAt);
  const auto close = entry.source.find(')', open);
  if (nameAt == std::string::npos || open == std::string::npos || close == std::string::npos) {
    *error = entry.name + ": the signature is unreadable";
    return false;
  }
  // The return type: the last token before the function name.
  const auto typeEnd = entry.source.find_last_not_of(" \t\n", nameAt - 1);
  if (typeEnd != std::string::npos) {
    const auto typeBegin = entry.source.find_last_of(" \t\n", typeEnd);
    *returnType = entry.source.substr(typeBegin + 1, typeEnd - typeBegin);
  }
  if (returnType->empty()) {
    *error = entry.name + ": the return type is unreadable";
    return false;
  }
  const std::string list = entry.source.substr(open + 1, close - open - 1);
  size_t start = 0;
  while (start <= list.size()) {
    size_t end = list.find(',', start);
    if (end == std::string::npos) {
      end = list.size();
    }
    std::string item = list.substr(start, end - start);
    start = end + 1;
    // A stray parameter annotation from the retired role model is dropped rather than read: the
    // signature carries no roles, the call site decides every parameter's source.
    size_t markerAt = item.find("/*@in*/");
    while (markerAt != std::string::npos) {
      item.erase(markerAt, 7);
      markerAt = item.find("/*@in*/");
    }
    const auto first = item.find_first_not_of(" \t\n");
    const auto last = item.find_last_not_of(" \t\n");
    if (first == std::string::npos) {
      continue;
    }
    item = item.substr(first, last - first + 1);
    uint32_t arrayCount = 0;
    if (!item.empty() && item.back() == ']') {
      const auto bracket = item.rfind('[');
      if (bracket == std::string::npos) {
        *error = entry.name + ": the parameter '" + item + "' has an unreadable array length";
        return false;
      }
      arrayCount = static_cast<uint32_t>(std::atoi(item.c_str() + bracket + 1));
      if (arrayCount == 0) {
        *error = entry.name + ": the parameter '" + item + "' has an invalid array length";
        return false;
      }
      item = item.substr(0, bracket);
      const auto trim = item.find_last_not_of(" \t");
      item = trim == std::string::npos ? "" : item.substr(0, trim + 1);
    }
    // Split on the last space: the type may carry a precision qualifier ("highp vec2"), which
    // stays part of the type; the name is always the final token.
    const auto space = item.find_last_of(" \t");
    if (space == std::string::npos || space == 0 || space + 1 >= item.size()) {
      *error = entry.name + ": the parameter '" + item + "' needs a type and a name";
      return false;
    }
    std::string type = item.substr(0, space);
    const std::string name = item.substr(space + 1);
    if (name.find(' ') != std::string::npos || name.find('\t') != std::string::npos) {
      *error = entry.name + ": the parameter name '" + name + "' must be one token";
      return false;
    }
    // The array length may sit on the type ("vec4[17] kernelSlots") instead of the name.
    const auto typeBracket = type.find('[');
    if (typeBracket != std::string::npos) {
      if (arrayCount != 0) {
        *error = entry.name + ": the parameter '" + name + "' declares its array length twice";
        return false;
      }
      arrayCount = static_cast<uint32_t>(std::atoi(type.c_str() + typeBracket + 1));
      type = type.substr(0, typeBracket);
      const auto trim = type.find_last_not_of(" \t");
      type = trim == std::string::npos ? "" : type.substr(0, trim + 1);
    }
    // The precision qualifier is not part of the SLType spelling.
    for (const char* qualifier : {"highp ", "mediump ", "lowp "}) {
      if (type.rfind(qualifier, 0) == 0) {
        type = type.substr(std::string(qualifier).size());
        break;
      }
    }
    if (arrayCount > 0) {
      // Every parameter is passed as one value; a fixed-length array argument needs the
      // per-element lowering that lands with the blur batch.
      *error = entry.name + ": the array parameter '" + name + "' is not supported";
      return false;
    }
    // Every parameter travels as one value argument later, so the type set is checked here and
    // fails closed with the function named.
    if (SLTypeFromName(type) == SLType::Void) {
      const char* reason = UnsupportedGlslTypeReason(type);
      *error = entry.name + ": the parameter '" + name + "' has the type '" + type +
               (reason != nullptr ? std::string("', which this tool does not carry: ") + reason
                                  : std::string("', which is not a shader type this tool knows"));
      return false;
    }
    OperatorParamInfo param = {};
    param.type = type;
    param.name = name;
    param.arrayCount = arrayCount;
    params->push_back(std::move(param));
    if (end == list.size()) {
      break;
    }
  }
  return true;
}

}  // namespace

bool CollectOperatorSignatures(const std::string& shaderDir,
                               std::vector<OperatorSignature>* signatures, std::string* error) {
  if (signatures == nullptr || error == nullptr) {
    return false;
  }
  std::vector<CatalogEntry> entries = {};
  if (!CollectCatalogEntries(shaderDir, &entries, error)) {
    return false;
  }
  for (const auto& entry : entries) {
    if (entry.opName.empty()) {
      continue;
    }
    OperatorSignature signature = {};
    signature.opName = entry.opName;
    signature.functionName = entry.name;
    signature.stage = entry.opStage;
    if (!DeriveOperatorParams(entry, &signature.returnType, &signature.params, error)) {
      return false;
    }
    // The generated parameter table is a C array, and a zero-length one is ill-formed: an operator
    // with no parameters would emit a header that cannot compile. Reject it while the .inc line is
    // still known.
    if (signature.params.empty()) {
      *error = entry.name + ": an operator needs at least one parameter";
      return false;
    }
    // The module sources: the dependency closure in compile order (callees before callers), the
    // same order the MSL module builder uses, so the manifest's includes always compile.
    std::set<std::string> closureDone = {};
    std::vector<const CatalogEntry*> closureOrdered = {};
    if (!CollectMslOrder(entries, entry, &closureDone, &closureOrdered, error)) {
      return false;
    }
    for (const auto* dependency : closureOrdered) {
      if (!dependency->path.empty()) {
        signature.includes.push_back(dependency->path);
      }
    }
    signatures->push_back(std::move(signature));
  }
  return true;
}

namespace {

/// Reads one operator dependency and expands its includes against the shader directory, so the
/// wrapper the SPIR-V module compiles sees the same text a stage build would.
std::string ReadExpandedOperatorSource(const std::string& shaderDir, const std::string& path) {
  std::ifstream file(shaderDir + "/" + path, std::ios::binary);
  if (!file.is_open()) {
    return "";
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  std::string error = {};
  return ExpandStageIncludes(buffer.str(), shaderDir, &error);
}

/// One entry of a library section: three pool offsets. The source may be text or SPIR-V words;
/// sourceSize is authoritative either way.
struct LibrarySectionEntry {
  uint32_t name = 0;
  uint32_t source = 0;
  uint32_t sourceSize = 0;
  uint32_t requires = 0;
};

struct LibrarySection {
  ShaderLibraryLanguage language = ShaderLibraryLanguage::GLSL;
  std::string pool = {};
  std::vector<LibrarySectionEntry> entries = {};
};

/// Appends one name/source/requires triple. Every string is NUL terminated so the runtime resolves
/// it through the pool; the source's length, not its terminator, decides how much is read.
void AppendLibraryEntry(LibrarySection* section, const std::string& name, const std::string& source,
                        const std::string& requires) {
  LibrarySectionEntry entry = {};
  entry.name = static_cast<uint32_t>(section->pool.size());
  section->pool += name;
  section->pool.push_back('\0');
  entry.source = static_cast<uint32_t>(section->pool.size());
  entry.sourceSize = static_cast<uint32_t>(source.size());
  section->pool += source;
  section->pool.push_back('\0');
  entry.requires = static_cast<uint32_t>(section->pool.size());
  section->pool += requires;
  section->pool.push_back('\0');
  section->entries.push_back(entry);
}

/// Appends one linkable SPIR-V module per operator: the payload the Vulkan stitching route links
/// against the main it prints from the IR. Operators the route cannot call (builtin wrappers with
/// no module source, array-parameter forms) are skipped; a signature that cannot be represented
/// fails the build instead of silently shrinking the runtime's operator set.
bool AppendSpirvSection(const std::string& shaderDir,
                        const std::vector<OperatorSignature>& signatures, LibrarySection* section,
                        std::string* error) {
  for (const auto& signature : signatures) {
    if (signature.includes.empty()) {
      continue;
    }
    std::vector<OperatorModuleParam> params = {};
    bool unsupported = false;
    for (const auto& param : signature.params) {
      if (param.arrayCount > 0) {
        unsupported = true;
        break;
      }
      const auto type = SLTypeFromName(param.type);
      if (type == SLType::Void) {
        *error = "SPIR-V section: '" + signature.functionName + "' has the parameter '" +
                 param.name + "' of type '" + param.type + "', which has no SLType";
        return false;
      }
      // An external sampler exists on OpenGL ES alone: it has no SPIR-V type, so a Vulkan program
      // can never call an operator that takes one and the module has nothing to compile.
      if (type == SLType::TextureExternalSampler) {
        unsupported = true;
        break;
      }
      params.push_back({type, false, 0});
    }
    if (unsupported) {
      continue;
    }
    const auto returnType = SLTypeFromName(signature.returnType);
    if (returnType == SLType::Void) {
      *error = "SPIR-V section: '" + signature.functionName + "' returns '" + signature.returnType +
               "', which has no SLType";
      return false;
    }
    std::vector<std::string> includeSources = {};
    includeSources.reserve(signature.includes.size());
    for (const auto& include : signature.includes) {
      auto source = ReadExpandedOperatorSource(shaderDir, include);
      if (source.empty()) {
        *error = "SPIR-V section: cannot read the dependency '" + include + "'";
        return false;
      }
      includeSources.push_back(std::move(source));
    }
    const auto wrapper = BuildOperatorWrapperSource(signature.functionName.c_str(), returnType,
                                                    params, includeSources);
    std::string compileError = {};
    const auto words = CompileSPIRVLibraryModule(wrapper, signature.functionName.c_str(),
                                                 signature.functionName.c_str(), &compileError);
    if (words.empty()) {
      *error = "SPIR-V section: '" + signature.functionName + "' did not compile: " + compileError;
      return false;
    }
    // The module is linked at runtime against the manifest's parameter table, so the compiled
    // function type and that table must agree before the module enters the bundle. The wrapper
    // synthesis alone cannot prove this: GLSL implicit conversions let a mis-parsed parameter
    // compile while the callee keeps its real type.
    std::string reflectError = {};
    const auto reflected =
        ReflectFunctionSignature(words, signature.functionName.c_str(), &reflectError);
    if (!reflectError.empty()) {
      *error = "SPIR-V section: cannot reflect '" + signature.functionName + "': " + reflectError;
      return false;
    }
    if (!MatchesDeclaredAbi(params, reflected)) {
      *error = "SPIR-V section: '" + signature.functionName +
               "' compiles to a different ABI than the manifest declares (module: " +
               DescribeAbi(reflected) + "; manifest: " + DescribeAbi(params) + ")";
      return false;
    }
    LibrarySectionEntry entry = {};
    entry.name = static_cast<uint32_t>(section->pool.size());
    section->pool += signature.functionName;
    section->pool.push_back('\0');
    while (section->pool.size() % sizeof(uint32_t) != 0) {
      section->pool.push_back('\0');
    }
    entry.source = static_cast<uint32_t>(section->pool.size());
    entry.sourceSize = static_cast<uint32_t>(words.size() * sizeof(uint32_t));
    const auto* bytes = reinterpret_cast<const char*>(words.data());
    section->pool.append(bytes, entry.sourceSize);
    entry.requires = static_cast<uint32_t>(section->pool.size());
    section->pool.push_back('\0');
    section->entries.push_back(entry);
  }
  return true;
}

}  // namespace

bool WriteShaderLibraryBundle(const std::string& shaderDir, const std::string& outPath,
                              StageCompiler* compiler, bool withWgsl, bool withHlsl, bool withSpirv,
                              std::string* error) {
  if (error == nullptr) {
    return false;
  }
  std::vector<CatalogEntry> entries = {};
  if (!CollectCatalogEntries(shaderDir, &entries, error)) {
    return false;
  }
  std::vector<const CatalogEntry*> sorted = {};
  for (const auto& entry : entries) {
    sorted.push_back(&entry);
  }
  std::sort(sorted.begin(), sorted.end(), [](const CatalogEntry* left, const CatalogEntry* right) {
    return left->name < right->name;
  });

  std::vector<OperatorSignature> signatures = {};
  if (!CollectOperatorSignatures(shaderDir, &signatures, error)) {
    return false;
  }

  LibrarySection glsl = {};
  glsl.language = ShaderLibraryLanguage::GLSL;
  glsl.entries.reserve(sorted.size());
  for (const CatalogEntry* entry : sorted) {
    AppendLibraryEntry(&glsl, entry->name, entry->source, RequiresOf(*entry));
  }

  LibrarySection msl = {};
  msl.language = ShaderLibraryLanguage::MSL;
  if (compiler != nullptr) {
    std::map<std::string, std::string> mslByName = {};
    std::set<std::string> mslSkipped = {};
    std::string support = {};
    if (!BuildCatalogMsl(entries, compiler, &mslByName, &mslSkipped, &support, error)) {
      return false;
    }
    msl.entries.reserve(sorted.size() + 2);
    for (const CatalogEntry* entry : sorted) {
      if (mslSkipped.count(entry->name) != 0) {
        continue;
      }
      const auto found = mslByName.find(entry->name);
      if (found == mslByName.end()) {
        *error = "MSL section: '" + entry->name + "' was never translated";
        return false;
      }
      AppendLibraryEntry(&msl, entry->name, found->second, RequiresOf(*entry));
    }
    // The support types the translator emitted travel once, under a name no catalog function can
    // claim; the assembling shader appends them ahead of the functions.
    const auto samplerEntry = mslByName.find("__msl_samplers__");
    if (samplerEntry != mslByName.end() && !samplerEntry->second.empty()) {
      AppendLibraryEntry(&msl, "__msl_samplers__", samplerEntry->second, "");
    }
    AppendLibraryEntry(&msl, "__msl_support__", support, "");
  }

  LibrarySection wgsl = {};
  wgsl.language = ShaderLibraryLanguage::WGSL;
  if (withWgsl) {
    if (compiler == nullptr) {
      *error = "the WGSL section needs the stage compiler";
      return false;
    }
    std::map<std::string, std::string> wgslByName = {};
    std::set<std::string> wgslSkipped = {};
    std::string support = {};
    if (!BuildCatalogWgsl(entries, compiler, &wgslByName, &wgslSkipped, &support, error)) {
      return false;
    }
    wgsl.entries.reserve(sorted.size() + 1);
    for (const CatalogEntry* entry : sorted) {
      if (wgslSkipped.count(entry->name) != 0) {
        continue;
      }
      const auto found = wgslByName.find(entry->name);
      if (found == wgslByName.end()) {
        *error = "WGSL section: '" + entry->name + "' was never translated";
        return false;
      }
      AppendLibraryEntry(&wgsl, entry->name, found->second, RequiresOf(*entry));
    }
    AppendLibraryEntry(&wgsl, "__wgsl_support__", support, "");
  }

  LibrarySection spirv = {};
  spirv.language = ShaderLibraryLanguage::SPIRV;
  if (withSpirv) {
    if (!AppendSpirvSection(shaderDir, signatures, &spirv, error)) {
      return false;
    }
  }

  LibrarySection hlsl = {};
  hlsl.language = ShaderLibraryLanguage::HLSL;
  if (withHlsl) {
    if (compiler == nullptr) {
      *error = "the HLSL section needs the stage compiler";
      return false;
    }
    std::map<std::string, std::string> hlslByName = {};
    std::set<std::string> hlslSkipped = {};
    std::string hlslSupport = {};
    if (!BuildCatalogHlsl(entries, compiler, &hlslByName, &hlslSkipped, &hlslSupport, error)) {
      return false;
    }
    hlsl.entries.reserve(sorted.size() + 1);
    for (const CatalogEntry* entry : sorted) {
      if (hlslSkipped.count(entry->name) != 0) {
        continue;
      }
      const auto found = hlslByName.find(entry->name);
      if (found == hlslByName.end()) {
        *error = "HLSL section: '" + entry->name + "' was never translated";
        return false;
      }
      AppendLibraryEntry(&hlsl, entry->name, found->second, RequiresOf(*entry));
    }
    AppendLibraryEntry(&hlsl, "__hlsl_support__", hlslSupport, "");
  }

  std::vector<LibrarySection*> sections = {&glsl};
  if (compiler != nullptr) {
    sections.push_back(&msl);
  }
  if (withWgsl) {
    sections.push_back(&wgsl);
  }
  if (withHlsl) {
    sections.push_back(&hlsl);
  }
  if (withSpirv) {
    sections.push_back(&spirv);
  }
  // An entry without text would let the runtime assemble a call the driver can never resolve, and
  // the failure would surface as an undefined function long after this build. Every entry carries
  // a body: the two OpenGL-only readers are left out of the sections instead of stored empty.
  for (const auto* section : sections) {
    for (const auto& entry : section->entries) {
      if (entry.sourceSize == 0) {
        *error = "the shader library bundle has an empty function in section " +
                 std::to_string(static_cast<uint32_t>(section->language));
        return false;
      }
    }
  }
  const uint32_t sectionCount = static_cast<uint32_t>(sections.size());
  std::vector<uint32_t> entryOffsets(sectionCount);
  std::vector<uint32_t> poolOffsets(sectionCount);
  uint32_t cursor =
      SHADER_LIBRARY_BUNDLE_HEADER_SIZE + sectionCount * SHADER_LIBRARY_BUNDLE_SECTION_SIZE;
  for (size_t index = 0; index < sections.size(); ++index) {
    entryOffsets[index] = cursor;
    cursor += static_cast<uint32_t>(sections[index]->entries.size() *
                                    SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE);
    poolOffsets[index] = cursor;
    cursor += static_cast<uint32_t>(sections[index]->pool.size());
  }
  std::string bundle = {};
  bundle.append(SHADER_LIBRARY_BUNDLE_MAGIC, sizeof(SHADER_LIBRARY_BUNDLE_MAGIC) - 1);
  AppendU32(&bundle, SHADER_LIBRARY_BUNDLE_VERSION);
  AppendU32(&bundle, SHADER_LIBRARY_BUNDLE_HEADER_SIZE);
  AppendU32(&bundle, sectionCount);
  uint32_t languageMask = 0;
  for (const auto* section : sections) {
    languageMask |= ShaderLibraryLanguageMask(section->language);
  }
  AppendU32(&bundle, languageMask);
  // A placeholder: the digest covers the sections written below, so it is filled in afterwards.
  AppendU64(&bundle, 0);
  for (size_t index = 0; index < sections.size(); ++index) {
    const auto* section = sections[index];
    AppendU32(&bundle, static_cast<uint32_t>(section->language));
    AppendU32(&bundle, static_cast<uint32_t>(section->entries.size()));
    AppendU32(&bundle, entryOffsets[index]);
    AppendU32(&bundle, poolOffsets[index]);
    AppendU32(&bundle, static_cast<uint32_t>(section->pool.size()));
    AppendU32(&bundle, 0);
  }
  // Each section's entry table is followed by its own pool, matching the offsets computed above;
  // writing every table first and every pool afterwards would desynchronize the second section's
  // declared offsets from the bytes on disk.
  for (const auto* section : sections) {
    for (const auto& entry : section->entries) {
      AppendU32(&bundle, entry.name);
      AppendU32(&bundle, entry.source);
      AppendU32(&bundle, entry.sourceSize);
      AppendU32(&bundle, entry.requires);
    }
    bundle += section->pool;
  }
  const uint64_t digest = HashBundle(bundle);
  for (size_t index = 0; index < SHADER_LIBRARY_BUNDLE_DIGEST_SIZE; ++index) {
    bundle[SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET + index] =
        static_cast<char>((digest >> (index * 8)) & 0xFFull);
  }
  std::ofstream out(outPath, std::ios::binary);
  if (!out.is_open()) {
    *error = "cannot write " + outPath;
    return false;
  }
  out.write(bundle.data(), static_cast<std::streamsize>(bundle.size()));
  if (!out) {
    *error = "cannot write " + outPath;
    return false;
  }
  const std::filesystem::path outputPath(outPath);
  const std::filesystem::path operatorHeader = outputPath.parent_path() / "GeneratedOperators.h";
  const std::filesystem::path operatorSource = outputPath.parent_path() / "GeneratedOperators.cpp";
  const std::filesystem::path operatorIds = outputPath.parent_path() / "GeneratedOperatorIDs.h";
  const std::filesystem::path operatorManifest =
      outputPath.parent_path() / "GeneratedOperatorManifest.h";
  return WriteGeneratedOperators(signatures, operatorHeader.string(), operatorSource.string(),
                                 operatorIds.string(), operatorManifest.string(), error);
}

}  // namespace tgfx
