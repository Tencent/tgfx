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

#include "cli/catalog/Signature.h"
#include <algorithm>
#include <charconv>

namespace tgfx {
bool ParseSignature(CatalogEntry* entry, size_t pos, std::string* error) {
  const auto& tokens = entry->tokens;
  auto fail = [&](const std::string& reason) {
    auto line = tokens.empty() ? 1 : tokens[std::min(pos, tokens.size() - 1)].line;
    *error = std::to_string(line) + ": " + reason;
    return false;
  };
  auto take = [&](const char* value) {
    if (pos == tokens.size() || tokens[pos].text != value) return false;
    ++pos;
    return true;
  };
  auto identifier = [&](std::string* out) {
    if (pos == tokens.size() || !tokens[pos].identifier) return false;
    *out = tokens[pos++].text;
    return true;
  };
  auto precision = [&]() { return take("highp") || take("mediump") || take("lowp"); };
  auto array = [&](uint32_t* count) {
    if (!take("[")) return true;
    if (*count || pos == tokens.size()) return false;
    const auto& n = tokens[pos++].text;
    auto end = n.data() + n.size();
    auto result = std::from_chars(n.data(), end, *count);
    return result.ec == std::errc{} && result.ptr == end && *count > 0 && take("]");
  };
  auto& signature = entry->signature;
  while (take("struct")) {
    std::string type;
    if (!identifier(&type) || !take("{")) return fail("expected a struct definition");
    while (pos < tokens.size() && tokens[pos].text != "}" && tokens[pos].text.rfind("//@", 0) != 0)
      ++pos;
    if (!take("}") || !take(";")) return fail("unterminated struct");
  }
  precision();
  if (!identifier(&signature.returnType) || !identifier(&entry->name) || !take("("))
    return fail("expected a function definition");
  if (!take(")")) {
    do {
      ParsedParam param;
      while (precision() || take("in") || take("const") || take("out") || take("inout")) {
        const auto& q = tokens[pos - 1].text;
        param.isOutput |= q == "out" || q == "inout";
      }
      if (!identifier(&param.type) || !array(&param.arrayCount) || !identifier(&param.name) ||
          !array(&param.arrayCount))
        return fail("invalid parameter in " + entry->name);
      signature.params.push_back(std::move(param));
    } while (take(","));
    if (!take(")")) return fail("expected ')' in " + entry->name);
  }
  if (!take("{")) return fail("expected a function body");
  entry->bodyStart = pos;
  size_t depth = 1;
  while (pos < tokens.size() && depth) {
    if (take("{")) ++depth;
    else if (take("}"))
      --depth;
    else if (tokens[pos].text.rfind("//@", 0) == 0)
      return fail("misplaced annotation");
    else
      ++pos;
  }
  if (depth) return fail("unterminated function body");
  if (pos != tokens.size())
    return fail("unexpected trailing tokens or more than one top-level function");
  return true;
}
}  // namespace tgfx
