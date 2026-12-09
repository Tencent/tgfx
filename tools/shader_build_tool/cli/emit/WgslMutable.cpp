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

#include "cli/emit/WgslMutable.h"
#include <string>
#include <vector>

namespace tgfx {
namespace {

std::vector<std::string> SplitWgslArguments(const std::string& arguments) {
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

std::string TrimWgsl(const std::string& text) {
  const size_t first = text.find_first_not_of(" \t\r\n");
  const size_t last = text.find_last_not_of(" \t\r\n");
  return first == std::string::npos ? "" : text.substr(first, last - first + 1);
}

}  // namespace

void MakeWgslParametersMutable(std::string* block) {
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

}  // namespace tgfx
