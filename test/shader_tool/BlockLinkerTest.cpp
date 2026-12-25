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

#include <string>
#include "cli/pipeline/BlockLinker.h"
#include "cli/pipeline/hlsl/HlslBlocks.h"
#include "core/BlockName.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(BlockLinkerTest, SeparatesHlslOverloadsAndPreservesDependencies) {
  const std::string overloads =
      "float mod(float x, float y) { return x - y * floor(x / y); }\n\n"
      "float2 mod(float2 x, float2 y) { return x - y * floor(x / y); }\n\n"
      "float3 mod(float3 x, float3 y) { return x - y * floor(x / y); }\n\n"
      "float4 mod(float4 x, float4 y) { return x - y * floor(x / y); }";
  const std::string caller = "float wrap(float x) { return mod(x, 2.0); }";
  TranslatedBlocks blocks = {};
  std::string error;
  ASSERT_TRUE(CollectHlslBlocks(overloads + "\n\n" + caller, &blocks.functions, &error)) << error;
  TextLanguagePlan plan = {};
  plan.functionName = BlockName;
  LinkedSection section = {};
  ASSERT_TRUE(LinkBlocks({"wrap"}, plan, blocks, "", &section, &error)) << error;
  EXPECT_EQ(section.entries.at("wrap"), caller);
  EXPECT_EQ(section.requires.at("wrap"), "mod");
  EXPECT_EQ(section.entries.at("mod"), overloads);
}

TEST(BlockLinkerTest, ReusesExistingLineBreaksBetweenDeclarations) {
  TranslatedBlocks blocks = {};
  blocks.declarations = {"first;\n", "second;\n\n", "third;", "fourth;\n", "\nfifth;"};
  TextLanguagePlan plan = {};
  plan.declarationName = [](const std::string&) { return std::string("group"); };
  LinkedSection section = {};
  std::string error;
  ASSERT_TRUE(LinkBlocks({"group"}, plan, blocks, "", &section, &error)) << error;
  EXPECT_EQ(section.entries.at("group"), "first;\n\nsecond;\n\nthird;\n\nfourth;\n\nfifth;");
}

}  // namespace tgfx
