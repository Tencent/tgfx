/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/verify/SectionSelfCheck.h"
#include <cctype>
#include <unordered_set>
#include <utility>

namespace tgfx {

namespace {

std::string PoolString(const LibrarySection& section, uint32_t offset) {
  const auto end = section.pool.find('\0', offset);
  return section.pool.substr(offset, end == std::string::npos ? std::string::npos : end - offset);
}

bool IsWordChar(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
}

/// Every whole-word identifier the source mentions. The members of a struct or the fields of a
/// call are identifiers too, so a name only counts when it is spelled on its own.
std::unordered_set<std::string> WordsOf(const std::string& source) {
  std::unordered_set<std::string> words = {};
  size_t offset = 0;
  while (offset < source.size()) {
    if (!IsWordChar(source[offset])) {
      ++offset;
      continue;
    }
    const auto begin = offset;
    while (offset < source.size() && IsWordChar(source[offset])) {
      ++offset;
    }
    words.insert(source.substr(begin, offset - begin));
  }
  return words;
}

}  // namespace

std::vector<std::string> SplitRequires(const std::string& list) {
  if (list.empty()) {
    return {};
  }
  std::vector<std::string> names = {};
  size_t offset = 0;
  while (offset <= list.size()) {
    const auto comma = list.find(',', offset);
    const auto end = comma == std::string::npos ? list.size() : comma;
    names.push_back(list.substr(offset, end - offset));
    if (comma == std::string::npos) {
      break;
    }
    offset = comma + 1;
  }
  return names;
}

bool CheckDependencies(const SectionDependencies& dependencies, SectionSelfCheckIssue* issue) {
  std::map<std::string, size_t> incoming = {};
  for (const auto& [name, edges] : dependencies) {
    incoming.try_emplace(name, 0);
    for (const auto& next : edges) {
      if (next.empty() || dependencies.count(next) == 0) {
        *issue = {name, next.empty() ? "empty dependency" : "unknown dependency " + next};
        return false;
      }
      ++incoming[next];
    }
  }
  // Peel off entries with no incoming edges. A cycle cannot be removed this way.
  std::vector<std::string> pending = {};
  for (const auto& [name, count] : incoming) {
    if (count == 0) pending.push_back(name);
  }
  while (!pending.empty()) {
    auto name = std::move(pending.back());
    pending.pop_back();
    for (const auto& next : dependencies.at(name)) {
      if (--incoming.at(next) == 0) pending.push_back(next);
    }
    incoming.erase(name);
  }
  if (!incoming.empty()) {
    *issue = {incoming.begin()->first, "unresolved due to a dependency cycle"};
    return false;
  }
  return true;
}

bool CheckSectionSelfConsistency(const LibrarySection& section,
                                 const std::set<std::string>& catalogNames,
                                 std::vector<SectionSelfCheckIssue>* issues) {
  SectionDependencies dependencies = {};
  for (const auto& raw : section.entries) {
    auto name = PoolString(section, raw.name);
    if (!dependencies.emplace(name, SplitRequires(PoolString(section, raw.requires))).second) {
      issues->push_back({name, "two entries share this name"});
      return false;
    }
  }
  SectionSelfCheckIssue issue = {};
  if (!CheckDependencies(dependencies, &issue)) {
    issues->push_back(std::move(issue));
    return false;
  }

  bool consistent = true;
  std::unordered_set<std::string> required = {};
  for (const auto& raw : section.entries) {
    const auto name = PoolString(section, raw.name);
    auto pending = dependencies.at(name);
    required.insert(pending.begin(), pending.end());
    std::unordered_set<std::string> reachable = {};
    while (!pending.empty()) {
      auto next = std::move(pending.back());
      pending.pop_back();
      if (reachable.insert(next).second) {
        const auto& edges = dependencies.at(next);
        pending.insert(pending.end(), edges.begin(), edges.end());
      }
    }
    for (const auto& word : WordsOf(section.pool.substr(raw.source, raw.sourceSize))) {
      if (word == name || dependencies.count(word) == 0 || reachable.count(word) != 0) {
        continue;
      }
      issues->push_back({name, "the source mentions " + word + " without requiring it"});
      consistent = false;
    }
  }

  // In an acyclic graph every component starts at an entry with no incoming edges.
  for (const auto& entry : dependencies) {
    if (catalogNames.count(entry.first) == 0 && required.count(entry.first) == 0) {
      issues->push_back({entry.first, "no entry requires it and the runtime never looks it up"});
      consistent = false;
    }
  }

  // A name the runtime looks up by symbol has to be an entry the section carries. A name an
  // entry only mentions is not something a lookup can find.
  for (const auto& name : catalogNames) {
    if (dependencies.count(name) != 0) {
      continue;
    }
    issues->push_back({name, "the runtime looks it up but the section carries no entry"});
    consistent = false;
  }
  return consistent;
}

}  // namespace tgfx
