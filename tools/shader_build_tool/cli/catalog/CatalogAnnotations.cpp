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
#include <vector>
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

/// The names of the file's top-level definitions, read from their signatures: every line that
/// opens no block and looks like a definition ("returnType name("), with the annotations, pragmas,
/// comments and preprocessor lines skipped. A struct declaration has no parameter list, so it
/// cannot match, and a line inside a body is never a definition.
/// The optional //@function name is only a cross-check against this parse.
std::vector<std::string> ExtractFunctionNames(const std::string& source, std::string* error) {
  std::vector<std::string> names = {};
  size_t lineStart = 0;
  int depth = 0;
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
    const bool isCode =
        first != std::string::npos && line[first] != '#' && line.compare(first, 2, "//") != 0;
    if (isCode && depth == 0) {
      const std::string text = line.substr(first);
      const auto open = text.find('(');
      const auto headEnd = open == std::string::npos
                               ? std::string::npos
                               : text.find_last_not_of(" \t", open > 0 ? open - 1 : 0);
      if (headEnd != std::string::npos) {
        const std::string head = text.substr(0, headEnd + 1);
        const auto space = head.find_last_of(" \t");
        if (space == std::string::npos || space == 0) {
          *error = "the function definition line has no return type: " + text;
          return {};
        }
        const std::string name = head.substr(space + 1);
        if (!IsIdentifierText(name)) {
          *error = "the function name is not an identifier: " + name;
          return {};
        }
        names.push_back(name);
      }
    }
    const auto comment = line.find("//");
    const auto codeEnd = comment == std::string::npos ? line.size() : comment;
    for (size_t index = 0; index < codeEnd; ++index) {
      if (line[index] == '{') {
        ++depth;
      } else if (line[index] == '}' && depth > 0) {
        --depth;
      }
    }
  }
  if (names.empty()) {
    *error = "no function definition found";
    return {};
  }
  return names;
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
  const auto parsedNames = ExtractFunctionNames(entry->source, error);
  if (parsedNames.empty()) {
    if (error->empty()) {
      *error = "no function definition found";
    }
    return false;
  }
  if (parsedNames.size() > 1) {
    // A catalog file is one entry: a second definition would be invisible to the name scan, so a
    // caller that mentions it builds no dependency edge and fails to link at runtime.
    *error = "the file defines more than one top-level function: " + parsedNames[1];
    return false;
  }
  const std::string& parsedName = parsedNames.front();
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
