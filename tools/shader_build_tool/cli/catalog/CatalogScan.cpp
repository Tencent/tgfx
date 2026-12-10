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
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>
#include "cli/catalog/CatalogAnnotations.h"

namespace tgfx {
namespace {

namespace fs = std::filesystem;

bool RejectIncludeDirective(const std::string& text, const fs::path& path, std::string* error) {
  size_t lineStart = 0;
  while (lineStart <= text.size()) {
    size_t lineEnd = text.find('\n', lineStart);
    if (lineEnd == std::string::npos) {
      lineEnd = text.size();
    }
    size_t cursor = text.find_first_not_of(" \t", lineStart);
    if (cursor != std::string::npos && cursor < lineEnd && text[cursor] == '#') {
      cursor = text.find_first_not_of(" \t", cursor + 1);
      if (cursor != std::string::npos && cursor < lineEnd &&
          text.compare(cursor, 7, "include") == 0) {
        const auto next = cursor + 7;
        if (next == lineEnd || text[next] == ' ' || text[next] == '\t' || text[next] == '<' ||
            text[next] == '"') {
          *error = path.string() +
                   ": catalog sources do not support #include; expand it into a catalog function";
          return false;
        }
      }
    }
    if (lineEnd == text.size()) {
      break;
    }
    lineStart = lineEnd + 1;
  }
  return true;
}

/// Reads one annotated source into an entry and appends it. A name the catalog already carries is
/// reported as a duplicate: two sources cannot define one function.
bool AppendCatalogFile(const fs::path& path, const std::string& shaderDir,
                       std::vector<CatalogEntry>* entries, std::string* error) {
  std::ifstream file(path, std::ios::binary);
  if (!file.is_open()) {
    *error = "cannot read " + path.string();
    return false;
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  if (!RejectIncludeDirective(buffer.str(), path, error)) {
    return false;
  }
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
  for (const auto& existing : *entries) {
    if (existing.name == entry.name) {
      *error = "duplicate function " + entry.name + " (" + path.string() + ")";
      return false;
    }
  }
  entries->push_back(std::move(entry));
  return true;
}

bool EntryNameLess(const CatalogEntry& left, const CatalogEntry& right) {
  return left.name < right.name;
}

/// Depth-first walk of the requirement graph that reports the first cycle it closes.
class RequirementCycleCheck {
 public:
  /// Visits every entry; returns false with the cycle named in error.
  bool run(const std::vector<CatalogEntry>& entries, std::string* error) {
    states.assign(entries.size(), 0);
    for (size_t index = 0; index < entries.size(); ++index) {
      if (!visit(index, entries, error)) {
        return false;
      }
    }
    return true;
  }

 private:
  bool visit(size_t index, const std::vector<CatalogEntry>& entries, std::string* error) {
    if (states[index] == 1) {
      return true;
    }
    if (states[index] == -1) {
      *error = "requirement cycle through " + entries[index].name;
      return false;
    }
    states[index] = -1;
    for (const auto& required : entries[index].requires) {
      for (size_t other = 0; other < entries.size(); ++other) {
        if (entries[other].name == required && !visit(other, entries, error)) {
          return false;
        }
      }
    }
    states[index] = 1;
    return true;
  }

  // 0 is unvisited, -1 is on the current path, 1 is done.
  std::vector<int> states = {};
};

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
  // The geometry directory carries per-pixel edge-coverage formulas beside the vertex-side
  // layouts the printers append as plain text; only the coverage files join the scan, by name.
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
      if (!regularFile ||
          coverages->path().filename().string().rfind("_coverage.inc") == std::string::npos) {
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
        while (next < body.size() && (body[next] == ' ' || body[next] == '\t' ||
                                      body[next] == '\n' || body[next] == '\r')) {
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
  RequirementCycleCheck cycleCheck = {};
  if (!cycleCheck.run(entries, error)) {
    return false;
  }
  // The file system decides the iteration order, so every consumer downstream (the sections, the
  // support text, the operator signatures) is ordered by name here instead of by directory entry.
  // Without this the same sources produce different bundle bytes on different machines.
  std::sort(entries.begin(), entries.end(), EntryNameLess);
  *collected = std::move(entries);
  return true;
}

}  // namespace tgfx
