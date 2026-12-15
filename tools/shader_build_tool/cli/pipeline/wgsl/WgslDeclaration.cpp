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

#include "cli/pipeline/wgsl/WgslDeclaration.h"
#include <cctype>
#include "core/WordMatch.h"

namespace tgfx {

namespace {

bool isSpaceChar(char character) {
  return std::isspace(static_cast<unsigned char>(character)) != 0;
}

bool isIdentChar(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
}

}  // namespace

std::string WgslDeclaredName(const std::string& block) {
  size_t offset = 0;
  while (offset <= block.size()) {
    const auto end = block.find('\n', offset);
    const auto stop = end == std::string::npos ? block.size() : end;
    size_t pos = offset;
    while (pos < stop && isSpaceChar(block[pos])) {
      ++pos;
    }
    bool matched = false;
    if (pos + 2 <= stop && block.compare(pos, 2, "fn") == 0) {
      pos += 2;
      matched = true;
    } else if (pos + 5 <= stop && block.compare(pos, 5, "const") == 0) {
      pos += 5;
      matched = true;
    } else if (pos + 6 <= stop && block.compare(pos, 6, "struct") == 0) {
      pos += 6;
      matched = true;
    } else if (pos + 3 <= stop && block.compare(pos, 3, "var") == 0) {
      pos += 3;
      if (pos < stop && block[pos] == '<') {
        const size_t close = block.find('>', pos);
        if (close == std::string::npos || close >= stop) {
          matched = false;
        } else {
          pos = close + 1;
          matched = true;
        }
      } else {
        matched = true;
      }
    }
    if (matched) {
      const size_t keywordsEnd = pos;
      while (pos < stop && isSpaceChar(block[pos])) {
        ++pos;
      }
      if (pos > keywordsEnd) {
        const size_t nameStart = pos;
        while (pos < stop && isIdentChar(block[pos])) {
          ++pos;
        }
        if (pos > nameStart) {
          return block.substr(nameStart, pos - nameStart);
        }
      }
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
