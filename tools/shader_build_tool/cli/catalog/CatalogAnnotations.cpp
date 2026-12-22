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
bool ParseAnnotatedFunction(const std::string& text, CatalogEntry* entry, std::string* error) {
  if (!ScanSource(text, entry, error)) return false;
  size_t start = 0;
  for (const auto& token : entry->tokens) {
    const auto& tag = token.text;
    if (tag.rfind("//@", 0) != 0) break;
    if (tag.rfind("//@op ", 0) == 0 && entry->opName.empty() && IsIdentifier(tag.substr(6))) {
      entry->opName = tag.substr(6);
      entry->opLine = token.line;
    } else if (tag == "//@vert" && entry->opStage.empty()) {
      entry->opStage = "vertex";
    } else {
      *error = std::to_string(token.line) + ": unknown, malformed or duplicate annotation " + tag;
      return false;
    }
    ++start;
  }
  if (entry->opName.empty() && !entry->opStage.empty()) {
    *error = std::to_string(entry->tokens.front().line) + ": //@vert requires //@op";
    return false;
  }
  if (!entry->opName.empty() && entry->opStage.empty()) entry->opStage = "fragment";
  return ParseSignature(entry, start, error);
}
}  // namespace tgfx
