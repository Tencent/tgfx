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

#pragma once

#include <map>
#include <set>
#include <string>
#include "cli/pipeline/TextLanguagePlan.h"

namespace tgfx {

/// One text language's linked entries: the text by name, beside the comma-separated requires list
/// that says which other entries each one pulls in.
struct LinkedSection {
  std::map<std::string, std::string> entries = {};
  std::map<std::string, std::string>
  requires = {};
};

/**
 * Links one translated language: names every block into an entry, records what each entry mentions
 * as its requires list, and drops the entries no function mentions and the runtime never looks up.
 * Every catalog name must have become an entry.
 *
 * The mention scan walks every entry's text once and matches whole words against the entry-name
 * table, so the cost is the total text length rather than the square of the entry count. The
 * requires list is in name order, which keeps the bundle bytes reproducible.
 * @param catalogNames  The names the catalog declares; every one must end up an entry.
 * @param plan          The language plan, for the two block namers.
 * @param blocks        The translated blocks to link.
 * @param errorPrefix   The section prefix every error carries ("WGSL section: ").
 * @param section       Receives the linked entries and their requires lists.
 * @param error         Receives the failure reason.
 * @return              True when every catalog name is an entry.
 */
bool LinkBlocks(const std::set<std::string>& catalogNames, const TextLanguagePlan& plan,
                const TranslatedBlocks& blocks, const std::string& errorPrefix,
                LinkedSection* section, std::string* error);

}  // namespace tgfx
