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

#include "cli/pipeline/wgsl/WgslRewrite.h"
#include <cctype>
#include <map>
#include <set>
#include <string>

namespace tgfx {
namespace {

bool IsWgslWordChar(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
}

bool IsWgslSpaceChar(char character) {
  return std::isspace(static_cast<unsigned char>(character)) != 0;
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

/// Rewrites every `name : ptr<function, T>` parameter to `name : T`. Tint spells every parameter as
/// a function pointer while the runtime calls pass values, so the wrapper goes.
std::string StripParameterPointers(const std::string& text) {
  static constexpr const char* POINTER = "ptr<function,";
  const size_t pointerLength = std::char_traits<char>::length(POINTER);
  std::string result = {};
  result.reserve(text.size());
  size_t position = 0;
  while (position < text.size()) {
    const size_t hit = text.find(POINTER, position);
    if (hit == std::string::npos) {
      break;
    }
    const size_t afterPointer = hit + pointerLength;
    // `name :` sits before the keyword, with whitespace allowed on either side of the colon.
    size_t colon = hit;
    while (colon > position && std::isspace(static_cast<unsigned char>(text[colon - 1])) != 0) {
      --colon;
    }
    if (colon == position || text[colon - 1] != ':') {
      result.append(text, position, afterPointer - position);
      position = afterPointer;
      continue;
    }
    size_t nameEnd = colon - 1;
    while (nameEnd > position && std::isspace(static_cast<unsigned char>(text[nameEnd - 1])) != 0) {
      --nameEnd;
    }
    size_t nameStart = nameEnd;
    while (nameStart > position && IsWgslWordChar(text[nameStart - 1])) {
      --nameStart;
    }
    size_t typeStart = afterPointer;
    while (typeStart < text.size() &&
           std::isspace(static_cast<unsigned char>(text[typeStart])) != 0) {
      ++typeStart;
    }
    const size_t typeEnd = text.find('>', typeStart);
    if (nameStart == nameEnd || typeEnd == std::string::npos || typeEnd == typeStart) {
      result.append(text, position, afterPointer - position);
      position = afterPointer;
      continue;
    }
    result.append(text, position, nameStart - position);
    result.append(text, nameStart, nameEnd - nameStart);
    result += " : ";
    result.append(text, typeStart, typeEnd - typeStart);
    position = typeEnd + 1;
  }
  result.append(text, position, text.size() - position);
  return result;
}

/// Turns the translator's dereference forms back into plain reads: `(*(x))` becomes `(x)` and
/// `*(x)` becomes `x`.
std::string StripDereferences(const std::string& text) {
  std::string parenthesized = {};
  parenthesized.reserve(text.size());
  size_t position = 0;
  while (position < text.size()) {
    const size_t hit = text.find("(*(", position);
    if (hit == std::string::npos) {
      break;
    }
    const size_t nameStart = hit + 3;
    size_t nameEnd = nameStart;
    while (nameEnd < text.size() && IsWgslWordChar(text[nameEnd])) {
      ++nameEnd;
    }
    if (nameEnd > nameStart && text.compare(nameEnd, 2, "))") == 0) {
      parenthesized.append(text, position, hit - position);
      parenthesized += '(';
      parenthesized.append(text, nameStart, nameEnd - nameStart);
      parenthesized += ')';
      position = nameEnd + 2;
    } else {
      parenthesized.append(text, position, hit + 3 - position);
      position = hit + 3;
    }
  }
  parenthesized.append(text, position, text.size() - position);
  std::string result = {};
  result.reserve(parenthesized.size());
  position = 0;
  while (position < parenthesized.size()) {
    const size_t hit = parenthesized.find("*(", position);
    if (hit == std::string::npos) {
      break;
    }
    const size_t nameStart = hit + 2;
    size_t nameEnd = nameStart;
    while (nameEnd < parenthesized.size() && IsWgslWordChar(parenthesized[nameEnd])) {
      ++nameEnd;
    }
    if (nameEnd > nameStart && nameEnd < parenthesized.size() && parenthesized[nameEnd] == ')') {
      result.append(parenthesized, position, hit - position);
      result.append(parenthesized, nameStart, nameEnd - nameStart);
      position = nameEnd + 1;
    } else {
      result.append(parenthesized, position, hit + 2 - position);
      position = hit + 2;
    }
  }
  result.append(parenthesized, position, parenthesized.size() - position);
  return result;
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
  *text = StripParameterPointers(*text);
  *text = StripDereferences(*text);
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

std::string WgslDeclaredName(const std::string& block) {
  size_t offset = 0;
  while (offset <= block.size()) {
    const auto end = block.find('\n', offset);
    const auto stop = end == std::string::npos ? block.size() : end;
    size_t pos = offset;
    while (pos < stop && IsWgslSpaceChar(block[pos])) {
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
      while (pos < stop && IsWgslSpaceChar(block[pos])) {
        ++pos;
      }
      if (pos > keywordsEnd) {
        const size_t nameStart = pos;
        while (pos < stop && IsWgslWordChar(block[pos])) {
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

}  // namespace tgfx
