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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/catalog/CatalogAnnotations.h"
#include <cctype>
#include <string>
#include "cli/catalog/CatalogSource.h"

namespace tgfx {
namespace {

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

}  // namespace

bool ParseAnnotatedFunction(const std::string& text, CatalogEntry* entry, std::string* error) {
  std::string source = {};
  std::string declaredName = {};
  size_t lineStart = 0;
  size_t lineNo = 0;
  while (lineStart <= text.size()) {
    ++lineNo;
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
      entry->opLine = lineNo;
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
  if (entry->opName.empty() && !entry->opStage.empty()) {
    *error = "a //@frag or //@vert line belongs to a //@op operator";
    return false;
  }
  // A declared operator serves the fragment stage unless it says //@vert, so the common case
  // carries no stage line.
  if (!entry->opName.empty() && entry->opStage.empty()) {
    entry->opStage = "fragment";
  }
  return true;
}

}  // namespace tgfx
