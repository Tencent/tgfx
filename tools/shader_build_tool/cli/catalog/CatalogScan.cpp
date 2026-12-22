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
#include <filesystem>
#include <fstream>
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
  CatalogEntry entry = {};
  std::error_code relativeError = {};
  entry.path = fs::relative(path, fs::path(shaderDir), relativeError).generic_string();
  if (relativeError) {
    *error = "cannot make " + path.string() + " relative to " + shaderDir + ": " +
             relativeError.message();
    return false;
  }
  std::string parseError = {};
  if (!ParseAnnotatedFunction(buffer.str(), &entry, &parseError)) {
    *error = path.string() + ": " + parseError;
    return false;
  }
  entries->push_back(std::move(entry));
  return true;
}

bool EntryNameLess(const CatalogEntry& left, const CatalogEntry& right) {
  return left.name == right.name ? left.path < right.path : left.name < right.name;
}

}  // namespace

bool CollectCatalogEntries(const std::string& shaderDir, std::vector<CatalogEntry>* collected,
                           std::string* error) {
  if (collected == nullptr || error == nullptr) {
    return false;
  }
  // Every file system call reports through an error code: a throwing overload would skip the
  // tool's error channel and end the process with no message at all.
  std::error_code scanError = {};
  const fs::path root = fs::path(shaderDir) / "fn";
  const bool hasRoot = fs::exists(root, scanError);
  if (scanError) {
    *error = "cannot inspect " + root.string() + ": " + scanError.message();
    return false;
  }
  if (!hasRoot) {
    *error = "no fn directory under " + shaderDir;
    return false;
  }
  // The geometry directory sits beside the fn tree rather than under it, so it gets its own pass.
  // Every regular file joins the scan: a source without //@op is a dependency candidate, exactly as
  // the helper files under fn are.
  std::vector<CatalogEntry> entries = {};
  auto files = fs::recursive_directory_iterator(root, fs::directory_options::none, scanError);
  for (; !scanError && files != fs::recursive_directory_iterator(); files.increment(scanError)) {
    std::error_code kindError = {};
    const bool regularFile = files->is_regular_file(kindError);
    if (kindError) {
      *error = "cannot inspect " + files->path().string() + ": " + kindError.message();
      return false;
    }
    if (!regularFile) {
      continue;
    }
    if (!AppendCatalogFile(files->path(), shaderDir, &entries, error)) {
      return false;
    }
  }
  if (scanError) {
    *error = "cannot scan " + root.string() + ": " + scanError.message();
    return false;
  }
  const fs::path geometryRoot = fs::path(shaderDir) / "geometry";
  std::error_code geometryError = {};
  const bool hasGeometry = fs::exists(geometryRoot, geometryError);
  if (geometryError) {
    *error = "cannot inspect " + geometryRoot.string() + ": " + geometryError.message();
    return false;
  }
  if (hasGeometry) {
    auto coverages = fs::directory_iterator(geometryRoot, fs::directory_options::none, scanError);
    for (; !scanError && coverages != fs::directory_iterator(); coverages.increment(scanError)) {
      std::error_code kindError = {};
      const bool regularFile = coverages->is_regular_file(kindError);
      if (kindError) {
        *error = "cannot inspect " + coverages->path().string() + ": " + kindError.message();
        return false;
      }
      if (!regularFile) {
        continue;
      }
      if (!AppendCatalogFile(coverages->path(), shaderDir, &entries, error)) {
        return false;
      }
    }
    if (scanError) {
      *error = "cannot scan " + geometryRoot.string() + ": " + scanError.message();
      return false;
    }
  }
  if (entries.empty()) {
    *error = "the fn directory declares no functions";
    return false;
  }
  std::sort(entries.begin(), entries.end(), EntryNameLess);
  if (!BindDependencies(&entries, error)) return false;
  *collected = std::move(entries);
  return true;
}

}  // namespace tgfx
