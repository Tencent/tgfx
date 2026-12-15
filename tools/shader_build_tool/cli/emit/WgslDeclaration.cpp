/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3.0
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/emit/WgslDeclaration.h"
#include <regex>
#include "cli/emit/WordMatch.h"

namespace tgfx {

std::string WgslDeclaredName(const std::string& block) {
  static const std::regex declaration(R"(^\s*(?:fn|const|var(?:<[^>]*>)?|struct)\s+(\w+))");
  size_t offset = 0;
  while (offset <= block.size()) {
    const auto end = block.find('\n', offset);
    const auto stop = end == std::string::npos ? block.size() : end;
    std::smatch match = {};
    if (std::regex_search(block.begin() + static_cast<std::ptrdiff_t>(offset),
                          block.begin() + static_cast<std::ptrdiff_t>(stop), match, declaration)) {
      return match[1].str();
    }
    if (end == std::string::npos) {
      break;
    }
    offset = end + 1;
  }
  return {};
}

bool WgslMentions(const std::string& source, const std::string& name) {
  return MentionsWord(source, name);
}

}  // namespace tgfx
