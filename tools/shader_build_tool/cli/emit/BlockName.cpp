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

#include <cctype>
#include <sstream>
#include <string>
#include "cli/emit/BlockName.h"

namespace tgfx {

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

}  // namespace tgfx
