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

#include "cli/pipeline/wgsl/WgslBlocks.h"
#include <string>
#include <vector>
#include "core/BlockName.h"

namespace tgfx {
namespace {

int BraceDelta(const std::string& line) {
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

}  // namespace

bool CollectWgslBlocks(const std::string& wgsl, std::vector<std::string>* functions,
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

}  // namespace tgfx
