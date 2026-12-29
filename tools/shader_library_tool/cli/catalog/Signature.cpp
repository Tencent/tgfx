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
namespace {
struct SignatureCursor {
  const std::vector<SourceToken>& tokens;
  size_t& pos;
  std::string* error;

  bool fail(const std::string& reason) {
    auto line = tokens.empty() ? 1 : tokens[std::min(pos, tokens.size() - 1)].line;
    *error = std::to_string(line) + ": " + reason;
    return false;
  }
  bool take(const char* value) {
    if (pos == tokens.size() || tokens[pos].text != value) return false;
    ++pos;
    return true;
  }
  bool identifier(std::string* out) {
    if (pos == tokens.size() || !tokens[pos].identifier) return false;
    *out = tokens[pos++].text;
    return true;
  }
  bool precision() {
    return take("highp") || take("mediump") || take("lowp");
  }
  bool array(uint32_t* count) {
    if (!take("[")) return true;
    if (*count || pos == tokens.size()) return false;
    const auto& n = tokens[pos++].text;
    auto end = n.data() + n.size();
    auto result = std::from_chars(n.data(), end, *count);
    return result.ec == std::errc{} && result.ptr == end && *count > 0 && take("]");
  }
};
}  // namespace

bool ParseSignature(const std::vector<SourceToken>& tokens, size_t& pos, CatalogEntry* entry,
                    std::string* error) {
  SignatureCursor cursor{tokens, pos, error};
  auto& signature = entry->signature;
  cursor.precision();
  if (!cursor.identifier(&signature.returnType)) return cursor.fail("expected a return type");
  entry->nameToken = pos;
  std::string name;
  if (!cursor.identifier(&name) || !cursor.take("("))
    return cursor.fail("expected a function definition");
  if (!cursor.take(")")) {
    do {
      ParsedParam param;
      while (cursor.precision() || cursor.take("in") || cursor.take("const") ||
             cursor.take("out") || cursor.take("inout")) {
        const auto& qualifier = tokens[pos - 1].text;
        if (qualifier == "out" || qualifier == "inout") {
          return cursor.fail(name + ": shader library parameters cannot use out or inout");
        }
      }
      if (!cursor.identifier(&param.type) || !cursor.array(&param.arrayCount) ||
          !cursor.identifier(&param.name) || !cursor.array(&param.arrayCount))
        return cursor.fail("invalid parameter in " + name);
      signature.params.push_back(std::move(param));
    } while (cursor.take(","));
    if (!cursor.take(")")) return cursor.fail("expected ')' in " + name);
  }
  if (!cursor.take("{")) return cursor.fail("expected a function body");
  entry->bodyStart = pos;
  size_t depth = 1;
  while (pos < tokens.size() && depth) {
    if (cursor.take("{")) ++depth;
    else if (cursor.take("}"))
      --depth;
    else if (tokens[pos].text.rfind("//@", 0) == 0)
      return cursor.fail("misplaced annotation");
    else
      ++pos;
  }
  if (depth) return cursor.fail("unterminated function body");
  return true;
}
}  // namespace tgfx
