/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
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

#include "cli/pipeline/BlockLinker.h"
#include <cctype>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace tgfx {
namespace {

// Collectors can split overloads immediately after '}'. Keep a blank line between definitions.
void AppendBlock(std::string* entry, const std::string& block) {
  if (!entry->empty() && !block.empty()) {
    auto end = entry->size();
    while (end > 0 && (*entry)[end - 1] == '\n') {
      --end;
    }
    size_t start = 0;
    while (start < block.size() && block[start] == '\n') {
      ++start;
    }
    const auto breaks = entry->size() - end + start;
    if (breaks < 2) {
      entry->append(2 - breaks, '\n');
    }
  }
  *entry += block;
}

bool isWordChar(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
}

/// Every name in `entryNames` that the text mentions as a whole word. The scan walks the text
/// once: a whole-word mention is exactly one maximal run of word characters that equals the name.
std::set<std::string> mentionedNames(const std::string& text,
                                     const std::set<std::string>& entryNames) {
  std::set<std::string> mentioned = {};
  size_t position = 0;
  while (position < text.size()) {
    if (!isWordChar(text[position])) {
      ++position;
      continue;
    }
    const size_t start = position;
    while (position < text.size() && isWordChar(text[position])) {
      ++position;
    }
    const auto found = entryNames.find(text.substr(start, position - start));
    if (found != entryNames.end()) {
      mentioned.insert(*found);
    }
  }
  return mentioned;
}

}  // namespace

bool LinkBlocks(const std::set<std::string>& catalogNames, const TextLanguagePlan& plan,
                const TranslatedBlocks& blocks, const std::string& errorPrefix,
                LinkedSection* section, std::string* error) {
  // Every block becomes an entry named after the declaration it carries. A name that repeats is an
  // overload group, which one entry carries whole; a declaration block that names nothing is a
  // module directive the shell prints itself, so the bundle carries none.
  std::map<std::string, std::string> byName = {};
  for (const auto& block : blocks.functions) {
    const std::string name = plan.functionName(block);
    if (name.empty()) {
      *error = errorPrefix + "a translated block declares no name";
      return false;
    }
    AppendBlock(&byName[name], block);
  }
  if (plan.declarationName != nullptr) {
    for (const auto& block : blocks.declarations) {
      const std::string name = plan.declarationName(block);
      if (!name.empty()) {
        AppendBlock(&byName[name], block);
      }
    }
  }

  // An entry requires every declaration its text mentions, which is what lets a shader pull one
  // function and receive everything that function needs and nothing else.
  std::set<std::string> entryNames = {};
  for (const auto& entry : byName) {
    entryNames.insert(entry.first);
  }
  // The entries the section keeps: the names the runtime looks up, then everything those entries
  // mention, and so on. A name only a dropped entry mentions is dropped with it, so a transitive
  // dead declaration does not survive as dead weight the section check then reports.
  std::set<std::string> retained = catalogNames;
  std::vector<std::string> pending(catalogNames.begin(), catalogNames.end());
  while (!pending.empty()) {
    const auto name = pending.back();
    pending.pop_back();
    const auto found = byName.find(name);
    if (found == byName.end()) {
      continue;
    }
    std::set<std::string> mentioned = mentionedNames(found->second, entryNames);
    mentioned.erase(name);
    for (const auto& next : mentioned) {
      if (retained.insert(next).second) {
        pending.push_back(next);
      }
    }
  }
  std::map<std::string, std::string>
  requires = {};
  for (const auto& name : retained) {
    const auto found = byName.find(name);
    if (found == byName.end()) {
      continue;
    }
    std::set<std::string> mentioned = mentionedNames(found->second, entryNames);
    mentioned.erase(name);
    std::string list = {};
    for (const auto& next : mentioned) {
      if (!list.empty()) {
        list += ",";
      }
      list += next;
    }
    requires[name] = list;
  }

  // A declaration no kept entry mentions and the runtime never looks up is the wrapper's own
  // leftover: the dummy entry's output and the dummy samplers the collectors kept.
  for (const auto& name : retained) {
    const auto found = byName.find(name);
    if (found == byName.end()) {
      continue;
    }
    section->entries.emplace(name, found->second);
    section->requires.emplace(name, requires[name]);
  }
  for (const auto& name : catalogNames) {
    if (section->entries.count(name) == 0) {
      *error = errorPrefix + "'" + name + "' was never translated";
      return false;
    }
  }
  return true;
}

}  // namespace tgfx
