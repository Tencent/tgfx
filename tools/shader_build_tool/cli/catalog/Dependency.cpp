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

#include <string>
#include "cli/catalog/Dependency.h"

namespace tgfx {

std::string RequiresOf(const CatalogEntry& entry) {
  std::string requires = {};
  for (const auto& dependency : entry.requires) {
    if (!requires.empty()) {
      requires.push_back(',');
    }
    requires += dependency;
  }
  return requires;
}

bool TakesOpenGLOnlySampler(const CatalogEntry& entry) {
  const auto nameAt = entry.source.find(entry.name + "(");
  if (nameAt == std::string::npos) {
    return false;
  }
  const auto open = entry.source.find('(', nameAt);
  const auto close = entry.source.find(')', open);
  if (open == std::string::npos || close == std::string::npos) {
    return false;
  }
  const auto params = entry.source.substr(open + 1, close - open - 1);
  return params.find("sampler2DRect") != std::string::npos ||
         params.find("samplerExternalOES") != std::string::npos;
}

bool CollectDependencyOrder(const std::vector<CatalogEntry>& entries, const CatalogEntry& entry,
                            std::set<std::string>* done, std::vector<const CatalogEntry*>* ordered,
                            std::string* error) {
  if (!done->insert(entry.name).second) {
    return true;
  }
  for (const auto& required : entry.requires) {
    for (const auto& other : entries) {
      if (other.name == required && !CollectDependencyOrder(entries, other, done, ordered, error)) {
        return false;
      }
    }
  }
  ordered->push_back(&entry);
  return true;
}

}  // namespace tgfx
