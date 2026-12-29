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

#include "cli/pipeline/ShaderBlocks.h"
#include <cctype>

namespace tgfx {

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
