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
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/catalog/CatalogScan.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>
#include "cli/catalog/CatalogAnnotations.h"
#include "cli/catalog/Dependency.h"

namespace tgfx {
namespace {

namespace fs = std::filesystem;

bool AppendCatalogFile(const fs::path& path, const std::string& shaderDir,
                       std::vector<CatalogEntry>* entries, std::string* error) {
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    *error = "cannot read " + path.string();
    return false;
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  auto relative = path.lexically_relative(shaderDir).generic_string();
  std::string parseError = {};
  if (!ParseCatalogFile(buffer.str(), relative, entries, &parseError)) {
    *error = CatalogDiagnostic(path.generic_string(), parseError);
    return false;
  }
  return true;
}

}  // namespace

std::string CatalogDiagnostic(const std::string& path, const std::string& diagnostic) {
  size_t number = 0;
  const auto end = diagnostic.data() + diagnostic.size();
  auto parsed = std::from_chars(diagnostic.data(), end, number);
  if (parsed.ec != std::errc{} || parsed.ptr == end || *parsed.ptr != ':' || number == 0) {
    return path + ": " + diagnostic;
  }
  std::string message = path + ":" + diagnostic;
  std::ifstream file(path);
  std::string line;
  for (size_t i = 0; i < number; ++i) {
    if (!std::getline(file, line)) return message;
  }
  if (!line.empty() && line.back() == '\r') line.pop_back();
  // shaderc usually quotes the offending identifier but does not report a column.
  auto column = line.find_first_not_of(" \t");
  if (column == std::string::npos) return message;
  auto quote = diagnostic.find('\'');
  if (quote != std::string::npos) {
    auto close = diagnostic.find('\'', quote + 1);
    if (close != std::string::npos && close > quote + 1) {
      auto token = diagnostic.substr(quote + 1, close - quote - 1);
      auto pos = line.find(token);
      if (pos != std::string::npos && line.find(token, pos + token.size()) == std::string::npos) {
        column = pos;
      }
    }
  }
  auto indent = line.substr(0, column);
  for (auto& c : indent) {
    if (c != '\t') c = ' ';
  }
  return message + "\n  | " + line + "\n  | " + indent + "^";
}

bool CollectCatalogEntries(const std::string& shaderDir, std::vector<CatalogEntry>* collected,
                           std::string* error, std::vector<std::string>* warnings) {
  if (collected == nullptr || error == nullptr) {
    return false;
  }
  std::map<std::string, fs::path> files;
  for (const auto* folder : {"fn", "geometry"}) {
    auto root = fs::path(shaderDir) / folder;
    std::error_code ec;
    if (!fs::exists(root, ec) && !ec) continue;
    auto it = fs::recursive_directory_iterator(root, ec);
    for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
      if (it->path().extension() != ".glsl") continue;
      if (!it->is_regular_file(ec)) {
        if (ec) break;
        continue;
      }
      auto key = it->path().lexically_relative(shaderDir).generic_string();
      for (auto& ch : key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      auto result = files.emplace(key, it->path());
      if (!result.second) {
        *error = "case-conflicting shader paths: " + it->path().string() + " and " +
                 result.first->second.string();
        return false;
      }
    }
    if (ec) {
      *error = "cannot scan " + root.string() + ": " + ec.message();
      return false;
    }
  }
  std::vector<CatalogEntry> entries;
  for (const auto& file : files)
    if (!AppendCatalogFile(file.second, shaderDir, &entries, error)) return false;
  if (entries.empty()) {
    *error = "no catalog functions under fn or geometry";
    return false;
  }
  if (!BindDependencies(&entries, error, warnings)) {
    for (const auto& entry : entries) {
      if (error->find(entry.path + ":") == 0) {
        *error = CatalogDiagnostic((fs::path(shaderDir) / entry.path).generic_string(),
                                   error->substr(entry.path.size() + 1));
        break;
      }
    }
    return false;
  }
  *collected = std::move(entries);
  return true;
}

}  // namespace tgfx
