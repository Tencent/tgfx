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

#include "cli/emit/WordMatch.h"
#include <cctype>

namespace tgfx {

namespace {

bool IsWordChar(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
}

}  // namespace

bool MentionsWord(const std::string& source, const std::string& name) {
  size_t offset = 0;
  while ((offset = source.find(name, offset)) != std::string::npos) {
    const bool left = offset == 0 || !IsWordChar(source[offset - 1]);
    const size_t end = offset + name.size();
    const bool right = end >= source.size() || !IsWordChar(source[end]);
    if (left && right) {
      return true;
    }
    offset = end;
  }
  return false;
}

}  // namespace tgfx
