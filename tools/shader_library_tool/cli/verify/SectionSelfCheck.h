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

#pragma once

#include <map>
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

using SectionDependencies = std::map<std::string, std::vector<std::string>>;

/// An empty list has no edges. Empty items in a nonempty list are invalid references.
std::vector<std::string> SplitRequires(const std::string& list);

/// Checks all text entries, including components that no catalog root references.
bool CheckDependencies(const SectionDependencies& dependencies, SectionSelfCheckIssue* issue);

/**
 * Checks that a library section has a valid dependency graph and is self-contained:
 *   1. every declaration name an entry's source mentions is reachable through that entry's
 *      requires edges, so a shader never carries an undeclared name;
 *   2. no two entries share a name, so the runtime's per-name deduplication cannot pick one of two
 *      different texts;
 *   3. every entry is reachable from a catalog root, so nothing dead ships;
 *   4. every name the runtime looks up by symbol is an entry the section carries, so a lookup
 *      cannot ask for a name no entry provides.
 * @param section       The section to check.
 * @param catalogNames  The names the runtime looks up by symbol; they are the roots of the graph.
 * @param issues        Receives diagnostics. Invalid graphs stop the check before source analysis.
 * @return              True when the section is consistent.
 */
bool CheckSectionSelfConsistency(const LibrarySection& section,
                                 const std::set<std::string>& catalogNames,
                                 std::vector<SectionSelfCheckIssue>* issues);

}  // namespace tgfx
