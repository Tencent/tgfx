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

#include <set>
#include <string>
#include <vector>
#include "cli/emit/LibrarySection.h"
#include "cli/verify/SectionSelfCheck.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

LibrarySection MakeSection() {
  LibrarySection section = {};
  section.language = ShaderLibraryLanguage::WGSL;
  return section;
}

void Append(LibrarySection* section, const std::string& name, const std::string& source,
            const std::string& requires) {
  std::string error = {};
  ASSERT_TRUE(AppendLibraryEntry(section, name, source, requires, &error)) << error;
}

std::vector<SectionSelfCheckIssue> Check(const LibrarySection& section,
                                         const std::set<std::string>& catalogNames) {
  std::vector<SectionSelfCheckIssue> issues = {};
  CheckSectionSelfConsistency(section, catalogNames, &issues);
  return issues;
}

}  // namespace

TEST(SectionSelfCheckTest, AcceptsASectionWhoseEntriesReachWhatTheyMention) {
  auto section = MakeSection();
  Append(&section, "tgfxOp", "fn tgfxOp() { return tgfxHelper(); }", "tgfxHelper");
  Append(&section, "tgfxHelper", "fn tgfxHelper() { return 1.0; }", "");
  EXPECT_TRUE(Check(section, {"tgfxOp"}).empty());
}

TEST(SectionSelfCheckTest, ReportsANameTheSourceMentionsWithoutRequiring) {
  auto section = MakeSection();
  Append(&section, "tgfxOp", "fn tgfxOp() { return tgfxHelper(); }", "");
  Append(&section, "tgfxOther", "fn tgfxOther() { return 0.0; }", "tgfxHelper");
  Append(&section, "tgfxHelper", "fn tgfxHelper() { return 1.0; }", "");

  const auto issues = Check(section, {"tgfxOp", "tgfxOther"});
  ASSERT_EQ(issues.size(), 1u);
  EXPECT_EQ(issues[0].entry, "tgfxOp");
  EXPECT_NE(issues[0].detail.find("tgfxHelper"), std::string::npos);
}

TEST(SectionSelfCheckTest, ReportsAnEntryNoOtherEntryRequires) {
  auto section = MakeSection();
  Append(&section, "tgfxOp", "fn tgfxOp() { return 0.0; }", "");
  Append(&section, "tgfxUnused", "fn tgfxUnused() { return 1.0; }", "");

  const auto issues = Check(section, {"tgfxOp"});
  ASSERT_EQ(issues.size(), 1u);
  EXPECT_EQ(issues[0].entry, "tgfxUnused");
}

TEST(SectionSelfCheckTest, ReportsTwoEntriesThatShareAName) {
  auto section = MakeSection();
  Append(&section, "tgfxOp", "fn tgfxOp() { return 0.0; }", "");
  Append(&section, "tgfxOp", "fn tgfxOp() { return 1.0; }", "");

  const auto issues = Check(section, {"tgfxOp"});
  ASSERT_EQ(issues.size(), 1u);
  EXPECT_EQ(issues[0].entry, "tgfxOp");
}

TEST(SectionSelfCheckTest, MatchesWholeWordsOnly) {
  auto section = MakeSection();
  // tgfxHelperExtra is not an entry, and tgfxHelper is never mentioned as a word of its own, so the
  // requires edge is the only reason the helper reaches the shader.
  Append(&section, "tgfxOp", "fn tgfxOp() { return tgfxHelperExtra(); }", "tgfxHelper");
  Append(&section, "tgfxHelper", "fn tgfxHelper() { return 1.0; }", "tgfxOther");
  Append(&section, "tgfxOther", "fn tgfxOther() { return 0.0; }", "");

  EXPECT_TRUE(Check(section, {"tgfxOp", "tgfxOther"}).empty());
}

TEST(SectionSelfCheckTest, RejectsMissingAndEmptyDependencies) {
  for (const auto* list : {"missing", ",b", "b,", "b,,b"}) {
    auto section = MakeSection();
    Append(&section, "a", "fn a() {}", list);
    Append(&section, "b", "fn b() {}", "");
    const auto issues = Check(section, {"a", "b"});
    ASSERT_FALSE(issues.empty()) << list;
    EXPECT_EQ(issues.front().entry, "a");
  }
}

TEST(SectionSelfCheckTest, RejectsCyclesIncludingDisconnectedComponents) {
  for (const auto* list : {"a", "b"}) {
    auto section = MakeSection();
    Append(&section, "root", "fn root() {}", "");
    Append(&section, "a", "fn a() {}", list);
    Append(&section, "b", "fn b() {}", "a");
    const auto issues = Check(section, {"root"});
    ASSERT_FALSE(issues.empty());
    EXPECT_NE(issues.front().detail.find("cycle"), std::string::npos);
  }
}

TEST(SectionSelfCheckTest, AcceptsSharedTransitiveDependencies) {
  auto section = MakeSection();
  Append(&section, "a", "fn a() { d(); }", "b,c");
  Append(&section, "b", "fn b() { d(); }", "d");
  Append(&section, "c", "fn c() { d(); }", "d");
  Append(&section, "d", "fn d() {}", "");
  EXPECT_TRUE(Check(section, {"a"}).empty());
}

}  // namespace tgfx
