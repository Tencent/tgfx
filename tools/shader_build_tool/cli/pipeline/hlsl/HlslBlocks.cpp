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

#include "cli/pipeline/hlsl/HlslBlocks.h"
#include <cctype>
#include <string>
#include <vector>

namespace tgfx {
namespace {

/// The entry wrappers SPIRV-Cross emits. The match must start an identifier (whitespace or line
/// start immediately before it) so a function whose name merely ends in "main" — remain, xmain —
/// is not mistaken for the entry wrapper and silently dropped.
bool IsHlslEntrySignature(const std::string& trimmed) {
  static const char* const ENTRY_SIGNATURES[] = {"main(", "frag_main(", "vert_main(", "comp_main("};
  for (const char* signature : ENTRY_SIGNATURES) {
    const auto at = trimmed.find(signature);
    if (at == std::string::npos) {
      continue;
    }
    if (at == 0 || trimmed[at - 1] == ' ' || trimmed[at - 1] == '\t') {
      return true;
    }
  }
  return false;
}

}  // namespace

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
    } else if (IsHlslEntrySignature(trimmed)) {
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
  if (skippingStruct || skippingFunction) {
    // A struct or function head that never closed swallows the rest of the module; report it
    // instead of silently dropping every definition after it.
    *error = "the translated HLSL module has an unterminated struct or function";
    return false;
  }
  return SplitTopLevelBlocks(body, blocks, error);
}

}  // namespace tgfx
