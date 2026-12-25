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

#include "cli/catalog/CatalogSource.h"
#include <algorithm>
#include <cctype>
#include <sstream>

namespace tgfx {
namespace {
bool WordChar(char ch) {
  return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_';
}

bool IsIdentifier(const std::string& word) {
  return !word.empty() && !std::isdigit(static_cast<unsigned char>(word.front())) &&
         std::all_of(word.begin(), word.end(), WordChar);
}

}  // namespace

// Retain the original line on every token even when omitting blank lines from the library.
bool ScanSource(const std::string& text, std::vector<SourceToken>* tokens, std::string* source,
                std::string* error) {
  std::istringstream input(text);
  std::string line;
  size_t block = 0;
  size_t number = 0;
  while (std::getline(input, line)) {
    ++number;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::string code;
    for (size_t i = 0; i < line.size();) {
      if (block) {
        auto end = line.find("*/", i);
        if (end == std::string::npos) break;
        block = 0;
        i = end + 2;
      } else if (line.compare(i, 2, "//") == 0) {
        if (line.compare(i, 3, "//@") == 0) {
          auto annotation = line.substr(i, line.find_last_not_of(" \t") - i + 1);
          if (code.find_first_not_of(" \t") != std::string::npos) {
            *error = std::to_string(number) + ": annotations must occupy a separate line";
            return false;
          }
          tokens->push_back({annotation, number, false, source->size()});
        }
        break;
      } else if (line.compare(i, 2, "/*") == 0) {
        if (line.compare(i, 3, "/*@") == 0) {
          *error = std::to_string(number) + ": unsupported block annotation";
          return false;
        }
        block = number;
        code += ' ';
        i += 2;
      } else if (line[i] == '#') {
        *error = std::to_string(number) +
                 ": catalog sources do not support #include or other preprocessor directives";
        return false;
      } else if (std::isspace(static_cast<unsigned char>(line[i]))) {
        code += line[i++];
      } else {
        auto begin = i++;
        if (WordChar(line[begin]))
          while (i < line.size() && WordChar(line[i])) ++i;
        auto token = line.substr(begin, i - begin);
        tokens->push_back({token, number, IsIdentifier(token), source->size() + code.size()});
        code += token;
      }
    }
    if (code.find_first_not_of(" \t") != std::string::npos) *source += code + '\n';
  }
  if (block) {
    *error = std::to_string(block) + ": unterminated block comment";
    return false;
  }
  return true;
}
}  // namespace tgfx
