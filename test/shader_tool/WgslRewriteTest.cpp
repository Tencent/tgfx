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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <string>
#include "cli/pipeline/wgsl/WgslBlocks.h"
#include "cli/pipeline/wgsl/WgslNames.h"
#include "cli/pipeline/wgsl/WgslRewrite.h"
#include "gtest/gtest.h"

namespace tgfx {

TEST(WgslRewriteTest, KeepsExportsWithMainPrefix) {
  std::vector<std::string> functions, support;
  std::string error;
  ASSERT_TRUE(CollectWgslBlocks("fn mainColor() {}\nfn mainValue() {\n}\n@fragment\nfn main() {}\n",
                                &functions, &support, &error))
      << error;
  ASSERT_EQ(functions.size(), 2u);
  EXPECT_EQ(functions[0], "fn mainColor() {}\n");
  EXPECT_EQ(functions[1], "fn mainValue() {\n}\n");
}

TEST(WgslRewriteTest, ReservedParameterAvoidsExistingParametersAndLocals) {
  std::string text =
      "fn f(async : f32, async_ : f32) -> f32 { let async_0 = async; return async_0 + async_; }";
  RenameWgslReservedParameters(&text);
  EXPECT_EQ(text,
            "fn f(async_00 : f32, async_ : f32) -> f32 { let async_0 = async_00; return async_0 + "
            "async_; }");
}

TEST(WgslRewriteTest, KeepsNestedArrayTypesWhenRenamingParameters) {
  std::string text =
      "fn f(from : array<array<vec2<f32>, 2>, 3>, async : f32) { let x = from[0][0] * async; }";
  RenameWgslReservedParameters(&text);
  EXPECT_EQ(text,
            "fn f(from_ : array<array<vec2<f32>, 2>, 3>, async_ : f32) { let x = from_[0][0] * "
            "async_; }");
}

TEST(WgslRewriteTest, RenamesParameterReadsWithoutChangingMembers) {
  std::string text = "fn f(from : f32, data : Input) -> f32 { return data.from + from; }";
  RenameWgslReservedParameters(&text);
  EXPECT_EQ(text, "fn f(from_ : f32, data : Input) -> f32 { return data.from + from_; }");
}

TEST(WgslRewriteTest, RemovesTheTranslatorsAddressOf) {
  std::string text = "let y = accumulate(&value);";
  std::string error = {};
  ASSERT_TRUE(StripWgslPointers(&text, &error)) << error;
  EXPECT_EQ(text, "let y = accumulate(value);");
}

TEST(WgslRewriteTest, KeepsTheBitwiseAndBetweenOperands) {
  // A `&` that follows an operand is the bitwise AND; removing it would change the shader's
  // meaning while still parsing as a different identifier.
  std::string text = "let masked = a & b;";
  std::string error = {};
  ASSERT_TRUE(StripWgslPointers(&text, &error)) << error;
  EXPECT_EQ(text, "let masked = a & b;");
}

TEST(WgslRewriteTest, KeepsTheLogicalAnd) {
  std::string text = "let both = a &&b;";
  std::string error = {};
  ASSERT_TRUE(StripWgslPointers(&text, &error)) << error;
  EXPECT_EQ(text, "let both = a &&b;");
}

TEST(WgslRewriteTest, DistinguishesProductsAndNestedPointerTypes) {
  std::string text =
      "fn f(p : ptr<function, array<vec4<f32>, 4>>) { let n = a*(b) + 2 *(x); return *(p); }";
  std::string error;
  ASSERT_TRUE(StripWgslPointers(&text, &error)) << error;
  EXPECT_EQ(text, "fn f(p : array<vec4<f32>, 4>) { let n = a*(b) + 2 *(x); return p; }");
  text = "fn f(p : ptr<function, array<f32, 4>) {}";
  EXPECT_FALSE(StripWgslPointers(&text, &error));
}

TEST(WgslRewriteTest, RemovesTheDereferenceForms) {
  std::string text = "*(p) = 1.0;";
  std::string error = {};
  ASSERT_TRUE(StripWgslPointers(&text, &error)) << error;
  EXPECT_EQ(text, "p = 1.0;");

  std::string nested = "(*(p)) = 1.0;";
  error.clear();
  ASSERT_TRUE(StripWgslPointers(&nested, &error)) << error;
  EXPECT_EQ(nested, "(p) = 1.0;");
}

}  // namespace tgfx
