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
#include "cli/pipeline/wgsl/WgslRewrite.h"
#include "gtest/gtest.h"

namespace tgfx {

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
