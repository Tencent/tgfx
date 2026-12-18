/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3.0
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "cli/verify/SectionSelfCheck.h"
#include <cctype>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace tgfx {

namespace {

struct Entry {
  std::string name;
  std::string source;
  std::string requires;
};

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

std::vector<std::string> SplitRequires(const std::string& requires) {
  std::vector<std::string> names = {};
  size_t offset = 0;
  while (offset <= requires.size()) {
    const auto comma = requires.find(',', offset);
    const auto end = comma == std::string::npos ? requires.size() : comma;
    if (end > offset) {
      names.push_back(requires.substr(offset, end - offset));
    }
    if (comma == std::string::npos) {
      break;
    }
    offset = comma + 1;
  }
  return names;
}

}  // namespace

bool CheckSectionSelfConsistency(const LibrarySection& section,
                                 const std::set<std::string>& catalogNames,
                                 std::vector<SectionSelfCheckIssue>* issues) {
  std::vector<Entry> entries = {};
  std::unordered_map<std::string, size_t> byName = {};
  bool consistent = true;
  // 2. No two entries share a name, so the runtime's per-name deduplication cannot pick one of two
  // different texts.
  for (const auto& raw : section.entries) {
    Entry entry = {PoolString(section, raw.name), section.pool.substr(raw.source, raw.sourceSize),
                   PoolString(section, raw.requires)};
    if (byName.count(entry.name) != 0) {
      issues->push_back({entry.name, "two entries share this name"});
      consistent = false;
      continue;
    }
    byName.emplace(entry.name, entries.size());
    entries.push_back(std::move(entry));
  }

  // 1. A name the source mentions has to be reachable through the requires edges, so a shader that
  // pulls the entry also pulls what the entry needs.
  std::unordered_set<std::string> required = {};
  for (const auto& entry : entries) {
    for (const auto& name : SplitRequires(entry.requires)) {
      required.insert(name);
    }
    std::unordered_set<std::string> reachable = {};
    std::vector<std::string> pending = SplitRequires(entry.requires);
    while (!pending.empty()) {
      const auto name = pending.back();
      pending.pop_back();
      if (!reachable.insert(name).second) {
        continue;
      }
      const auto found = byName.find(name);
      if (found == byName.end()) {
        continue;
      }
      for (const auto& next : SplitRequires(entries[found->second].requires)) {
        pending.push_back(next);
      }
    }
    for (const auto& word : WordsOf(entry.source)) {
      if (word == entry.name || byName.count(word) == 0 || reachable.count(word) != 0) {
        continue;
      }
      issues->push_back({entry.name, "the source mentions " + word + " without requiring it"});
      consistent = false;
    }
  }

  // 3. An entry the runtime never looks up by symbol and no other entry requires is dead weight.
  for (const auto& entry : entries) {
    if (catalogNames.count(entry.name) != 0 || required.count(entry.name) != 0) {
      continue;
    }
    issues->push_back({entry.name, "no entry requires it and the runtime never looks it up"});
    consistent = false;
  }

  // 4. A name the runtime looks up by symbol has to be an entry the section carries. A name an
  // entry only mentions is not something a lookup can find.
  for (const auto& name : catalogNames) {
    if (byName.count(name) != 0) {
      continue;
    }
    issues->push_back({name, "the runtime looks it up but the section carries no entry"});
    consistent = false;
  }
  return consistent;
}

}  // namespace tgfx
