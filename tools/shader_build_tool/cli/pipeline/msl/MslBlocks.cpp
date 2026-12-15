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

#include "cli/pipeline/msl/MslBlocks.h"
#include <cctype>
#include <string>
#include <vector>

namespace tgfx {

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
  if (skippingStruct || skippingFunction) {
    // A struct or function head that never closed swallows the rest of the module; report it
    // instead of silently dropping every definition after it.
    *error = "the translated MSL module has an unterminated struct or function";
    return false;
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

}  // namespace tgfx
