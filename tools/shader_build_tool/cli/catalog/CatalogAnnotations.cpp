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

#include "cli/catalog/CatalogAnnotations.h"
#include "cli/catalog/CatalogSource.h"
#include "cli/catalog/Signature.h"
namespace tgfx {
bool ParseCatalogFile(const std::string& text, const std::string& path,
                      std::vector<CatalogEntry>* entries, std::string* error) {
  std::vector<SourceToken> tokens;
  std::string source;
  if (!ScanSource(text, &tokens, &source, error)) return false;
  if (tokens.empty()) {
    *error = "no definition";
    return false;
  }
  size_t pos = 0, offset = 0;
  while (pos < tokens.size()) {
    auto& entry = entries->emplace_back();
    entry.path = path;
    auto first = pos;
    // Keep a result struct with the function declaring it. Annotations bind to the function.
    while (pos < tokens.size() && tokens[pos].text == "struct") {
      auto start = pos;
      if (pos + 2 >= tokens.size() || !tokens[pos + 1].identifier || tokens[pos + 2].text != "{") {
        *error = std::to_string(tokens[start].line) + ": expected a struct definition";
        return false;
      }
      pos += 3;
      while (pos < tokens.size() && tokens[pos].text != "}" &&
             tokens[pos].text.rfind("//@", 0) != 0)
        ++pos;
      if (pos + 1 >= tokens.size() || tokens[pos].text != "}" || tokens[pos + 1].text != ";") {
        *error = std::to_string(tokens[start].line) + ": unterminated struct";
        return false;
      }
      pos += 2;
    }

    while (pos < tokens.size()) {
      const auto& token = tokens[pos];
      const auto& tag = token.text;
      if (tag.rfind("//@", 0) != 0) break;
      if ((tag == "//@op" || tag == "//@export") &&
          entry.visibility == CatalogEntry::Visibility::Private) {
        entry.visibility =
            tag == "//@op" ? CatalogEntry::Visibility::Operator : CatalogEntry::Visibility::Export;
        entry.opLine = token.line;
      } else if (tag == "//@vert" && entry.opStage.empty()) {
        entry.opStage = "vertex";
      } else {
        *error = std::to_string(token.line) + ": unknown, malformed or duplicate annotation " + tag;
        return false;
      }
      ++pos;
    }
    if (entry.visibility != CatalogEntry::Visibility::Operator && !entry.opStage.empty()) {
      *error = std::to_string(tokens[first].line) + ": //@vert requires //@op";
      return false;
    }
    if (entry.visibility == CatalogEntry::Visibility::Operator && entry.opStage.empty())
      entry.opStage = "fragment";
    if (!ParseSignature(tokens, pos, &entry, error)) return false;
    entry.bodyStart -= first;
    entry.nameToken -= first;
    auto end = pos == tokens.size() ? source.size() : tokens[pos].offset;
    if (pos < tokens.size() && tokens[pos].line != tokens[pos - 1].line) {
      end = source.find('\n', tokens[pos - 1].offset) + 1;
    }
    entry.source = source.substr(offset, end - offset);
    if (entry.source.back() != '\n') entry.source += '\n';
    entry.tokens.reserve(pos - first);
    for (size_t i = first; i < pos; ++i) {
      tokens[i].offset -= offset;
      entry.tokens.push_back(std::move(tokens[i]));
    }
    offset = end;
  }
  return true;
}
}  // namespace tgfx
