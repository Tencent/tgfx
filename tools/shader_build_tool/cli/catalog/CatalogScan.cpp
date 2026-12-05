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

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "cli/catalog/CatalogAnnotations.h"
#include "cli/catalog/CatalogScan.h"

namespace tgfx {

bool CollectCatalogEntries(const std::string& shaderDir, std::vector<CatalogEntry>* collected,
                           std::string* error) {
  namespace fs = std::filesystem;
  if (collected == nullptr || error == nullptr) {
    return false;
  }
  const fs::path root = fs::path(shaderDir) / "fn";
  if (!fs::exists(root)) {
    *error = "no fn directory under " + shaderDir;
    return false;
  }
  // The geometry directory carries per-pixel edge-coverage formulas beside the vertex-side
  // layouts the printers append as plain text; only the coverage files join the scan, by name.
  const fs::path geometryRoot = fs::path(shaderDir) / "geometry";
  std::vector<CatalogEntry> entries = {};
  for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator();
       ++it) {
    if (!it->is_regular_file()) {
      continue;
    }
    std::ifstream file(it->path(), std::ios::binary);
    if (!file.is_open()) {
      *error = "cannot read " + it->path().string();
      return false;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    CatalogEntry entry = {};
    entry.path = fs::relative(it->path(), shaderDir).generic_string();
    std::string parseError;
    if (!ParseAnnotatedFunction(buffer.str(), &entry, &parseError)) {
      *error = it->path().string() + ": " + parseError;
      return false;
    }
    for (const auto& existing : entries) {
      if (existing.name == entry.name) {
        *error = "duplicate function " + entry.name + " (" + it->path().string() + ")";
        return false;
      }
    }
    entries.push_back(std::move(entry));
  }
  if (fs::exists(geometryRoot)) {
    for (auto it = fs::directory_iterator(geometryRoot); it != fs::directory_iterator(); ++it) {
      if (!it->is_regular_file() ||
          it->path().filename().string().rfind("_coverage.inc") == std::string::npos) {
        continue;
      }
      std::ifstream file(it->path(), std::ios::binary);
      if (!file.is_open()) {
        *error = "cannot read " + it->path().string();
        return false;
      }
      std::ostringstream buffer;
      buffer << file.rdbuf();
      CatalogEntry entry = {};
      entry.path = fs::relative(it->path(), shaderDir).generic_string();
      std::string parseError;
      if (!ParseAnnotatedFunction(buffer.str(), &entry, &parseError)) {
        *error = it->path().string() + ": " + parseError;
        return false;
      }
      for (const auto& existing : entries) {
        if (existing.name == entry.name) {
          *error = "duplicate function " + entry.name + " (" + it->path().string() + ")";
          return false;
        }
      }
      entries.push_back(std::move(entry));
    }
  }
  if (entries.empty()) {
    *error = "the fn directory declares no functions";
    return false;
  }
  // Dependencies come from the bodies: every identifier followed by '(' that names another
  // catalog function is a call. Declared edges cannot drift because there are none to declare.
  std::set<std::string> names = {};
  for (const auto& entry : entries) {
    names.insert(entry.name);
  }
  for (auto& entry : entries) {
    std::set<std::string> called = {};
    const std::string& body = entry.source;
    for (size_t index = 0; index < body.size();) {
      const unsigned char c = static_cast<unsigned char>(body[index]);
      if (std::isalpha(c) || c == '_') {
        size_t end = index;
        while (end < body.size() &&
               (std::isalnum(static_cast<unsigned char>(body[end])) || body[end] == '_')) {
          ++end;
        }
        const std::string token = body.substr(index, end - index);
        size_t next = end;
        while (next < body.size() && (body[next] == ' ' || body[next] == '\t')) {
          ++next;
        }
        if (next < body.size() && body[next] == '(' && token != entry.name &&
            names.count(token) != 0) {
          called.insert(token);
        }
        index = end;
      } else {
        ++index;
      }
    }
    entry.requires.assign(called.begin(), called.end());
  }
  std::vector<int> state(entries.size(), 0);  // -1 visiting, 1 done
  std::function<bool(size_t)> visit = [&](size_t index) {
    if (state[index] == 1) {
      return true;
    }
    if (state[index] == -1) {
      *error = "requirement cycle through " + entries[index].name;
      return false;
    }
    state[index] = -1;
    for (const auto& required : entries[index].requires) {
      for (size_t other = 0; other < entries.size(); ++other) {
        if (entries[other].name == required && !visit(other)) {
          return false;
        }
      }
    }
    state[index] = 1;
    return true;
  };
  for (size_t index = 0; index < entries.size(); ++index) {
    if (!visit(index)) {
      return false;
    }
  }
  // The file system decides the iteration order, so every consumer downstream (the sections, the
  // support text, the operator signatures) is ordered by name here instead of by directory entry.
  // Without this the same sources produce different bundle bytes on different machines.
  std::sort(
      entries.begin(), entries.end(),
      [](const CatalogEntry& left, const CatalogEntry& right) { return left.name < right.name; });
  *collected = std::move(entries);
  return true;
}

}  // namespace tgfx
