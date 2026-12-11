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

#include "cli/emit/WgslRewrite.h"
#include <cctype>
#include <map>
#include <regex>
#include <set>
#include <string>

namespace tgfx {
namespace {

bool IsWgslWordChar(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
}

/// Whether the character can end an operand: a `&` right after one of these is the bitwise AND,
/// never the translator's address-of.
bool IsWgslValueEnd(char character) {
  return IsWgslWordChar(character) || character == ')' || character == ']';
}

void ReplaceWgslWord(std::string* text, const std::string& from, const std::string& to) {
  size_t offset = 0;
  while ((offset = text->find(from, offset)) != std::string::npos) {
    const bool leftOk = offset == 0 || !IsWgslWordChar((*text)[offset - 1]);
    const size_t end = offset + from.size();
    const bool rightOk = end >= text->size() || !IsWgslWordChar((*text)[end]);
    if (leftOk && rightOk) {
      text->replace(offset, from.size(), to);
      offset += to.size();
    } else {
      offset = end;
    }
  }
}

}  // namespace

std::string WgslBaseName(const std::string& raw, const std::set<std::string>& known) {
  if (known.count(raw) != 0) {
    return raw;
  }
  const std::string* best = nullptr;
  for (const auto& name : known) {
    if (raw.size() > name.size() && raw.compare(0, name.size(), name) == 0 &&
        raw[name.size()] == '_' && (best == nullptr || name.size() > best->size())) {
      best = &name;
    }
  }
  return best != nullptr ? *best : raw;
}

void RenameWgslWords(std::string* text, const std::map<std::string, std::string>& renames) {
  for (auto it = renames.rbegin(); it != renames.rend(); ++it) {
    ReplaceWgslWord(text, it->first, it->second);
  }
}

bool StripWgslPointers(std::string* text, std::string* error) {
  static const std::regex parameterRegex(R"((\w+)\s*:\s*ptr<function,\s*([^>]+)>)");
  *text = std::regex_replace(*text, parameterRegex, "$1 : $2");
  static const std::regex parenthesizedDereference(R"(\(\*\((\w+)\)\))");
  *text = std::regex_replace(*text, parenthesizedDereference, "($1)");
  static const std::regex dereferenceRegex(R"(\*\((\w+)\))");
  *text = std::regex_replace(*text, dereferenceRegex, "$1");
  std::string stripped;
  for (size_t index = 0; index < text->size(); ++index) {
    const char character = (*text)[index];
    if (character != '&') {
      stripped += character;
      continue;
    }
    // `&&` is the logical operator, and a `&` that follows an operand is the bitwise AND; only a
    // `&` in value position is the translator's address-of.
    const bool partOfLogicalAnd = (index > 0 && (*text)[index - 1] == '&') ||
                                  (index + 1 < text->size() && (*text)[index + 1] == '&');
    size_t previous = index;
    while (previous > 0 && std::isspace(static_cast<unsigned char>((*text)[previous - 1])) != 0) {
      --previous;
    }
    const bool bitwiseAnd = previous > 0 && IsWgslValueEnd((*text)[previous - 1]);
    const bool addressOf = !partOfLogicalAnd && !bitwiseAnd && index + 1 < text->size() &&
                           (std::isalpha(static_cast<unsigned char>((*text)[index + 1])) != 0 ||
                            (*text)[index + 1] == '_' || (*text)[index + 1] == '(');
    if (!addressOf) {
      stripped += character;
    }
  }
  *text = std::move(stripped);
  // The pass is a text rewrite, so it cannot tell an address-of from a bitwise and. The two
  // leftovers below are the forms it is supposed to have removed; seeing either means the
  // translator emitted a shape the rewrite does not cover, and the section would otherwise ship
  // text the runtime cannot compile.
  if (text->find("ptr<") != std::string::npos) {
    *error = "a WGSL parameter still carries the translator's pointer form";
    return false;
  }
  // A dereference can only stand where a value may start; a `*` right after a value is a
  // multiplication and must not be reported.
  for (size_t index = 0; index + 1 < text->size(); ++index) {
    if ((*text)[index] != '*' || (*text)[index + 1] != '(') {
      continue;
    }
    const bool valueBefore =
        index > 0 &&
        (std::isalnum(static_cast<unsigned char>((*text)[index - 1])) != 0 ||
         (*text)[index - 1] == '_' || (*text)[index - 1] == ')' || (*text)[index - 1] == ']');
    if (!valueBefore) {
      *error = "a WGSL body still dereferences a translator pointer";
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
