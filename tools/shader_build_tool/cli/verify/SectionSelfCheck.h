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

#pragma once

#include <set>
#include <string>
#include <vector>
#include "cli/emit/LibrarySection.h"

namespace tgfx {

/// One self-consistency violation of a library section.
struct SectionSelfCheckIssue {
  /// The entry that carries the problem, or the repeated name for a duplicate.
  std::string entry;
  /// What is wrong, in one sentence.
  std::string detail;
};

/**
 * Checks that one library section is self-contained, the four properties a shader that pulls a few
 * entries relies on:
 *   1. every declaration name an entry's source mentions is reachable through that entry's
 *      requires edges, so a shader never carries an undeclared name;
 *   2. no two entries share a name, so the runtime's per-name deduplication cannot pick one of two
 *      different texts;
 *   3. no entry outside the catalog is unreachable from another entry, so nothing dead ships;
 *   4. every name the runtime looks up by symbol is an entry the section carries, so a lookup
 *      cannot ask for a name no entry provides.
 * @param section       The section to check.
 * @param catalogNames  The names the runtime looks up by symbol; they are the roots of the graph.
 * @param issues        Receives every violation; empty when the section is consistent.
 * @return              True when the section is consistent.
 */
bool CheckSectionSelfConsistency(const LibrarySection& section,
                                 const std::set<std::string>& catalogNames,
                                 std::vector<SectionSelfCheckIssue>* issues);

}  // namespace tgfx
