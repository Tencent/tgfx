///////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License");
//  you may not use this file except in compliance with the License.
//  You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include <string>
#include "gpu/ProgramAssembler.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/printers/WGSLDialect.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

// A program whose vertex stage calls the one vertex-stage operator and whose fragment stage calls a
// fragment-stage one: the shape the per-stage split of the operator library has to keep apart.
void BuildTwoStageProgram(ProgramIRBuilder* builder) {
  builder->SetStage(ShaderStage::Vertex);
  const auto zero = builder->CreateConstant(0.0f);
  const auto one = builder->CreateConstant(1.0f);
  const auto matrix = builder->CreateSlot(SLType::Float3x3, "matrix");
  const auto position = builder->CreateSlot(SLType::Float2, "position");
  const auto offset = builder->CreateSlot(SLType::Float2, "offset");
  builder->AssignSlot(matrix, builder->CreateConstruct(
                                  SLType::Float3x3, {one, one, one, one, one, one, one, one, one}));
  builder->AssignSlot(position, builder->CreateConstruct(SLType::Float2, {zero, one}));
  builder->AssignSlot(offset, builder->CreateConstruct(SLType::Float2, {zero, zero}));
  builder->CreateCall(
      OperatorID::TransformPosition,
      {builder->ReadSlot(matrix), builder->ReadSlot(position), builder->ReadSlot(offset)});
  builder->StorePosition(builder->CreateConstruct(SLType::Float4, {zero, zero, zero, one}));

  builder->SetStage(ShaderStage::Fragment);
  const auto white = builder->CreateConstant(1.0f);
  const auto input = builder->CreateSlot(SLType::Float4, "inputColor");
  builder->AssignSlot(input,
                      builder->CreateConstruct(SLType::Float4, {white, white, white, white}));
  const auto luma = builder->CreateCall(
      OperatorID::Luma, {builder->ReadSlot(input), builder->CreateConstant(0.299f),
                         builder->CreateConstant(0.587f), builder->CreateConstant(0.114f)});
  builder->StoreColorOutput(luma);
}

// The dialect whose section this build's bundle carries, or null when it carries neither of the
// two text sections a test can assemble.
const TextDialect* BundleDialect() {
  if (ShaderLibraryBundle::Get().hasLanguage(ShaderLibraryLanguage::GLSL)) {
    return &GLSLPrinter::Dialect(false);
  }
  if (ShaderLibraryBundle::Get().hasLanguage(ShaderLibraryLanguage::WGSL)) {
    return &WGSLDialect();
  }
  return nullptr;
}

}  // namespace

TEST(ProgramAssemblerTest, SplitsTheOperatorLibraryPerStage) {
  // The dialects whose sections this build's bundle carries; a build that embeds neither has
  // nothing to assemble here.
  const TextDialect* dialect = BundleDialect();
  if (dialect == nullptr) {
    GTEST_SKIP() << "the embedded bundle carries neither a GLSL nor a WGSL section";
  }

  ProgramIRBuilder builder = {};
  BuildTwoStageProgram(&builder);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string functions = {};
  std::string vertexFunctions = {};
  ASSERT_TRUE(ProgramAssembler().assemble(builder.IR(), *dialect, &vertexBody, &fragmentBody,
                                          &functions, &vertexFunctions));

  // The vertex shell carries the vertex-stage operator alone; the fragment ones may read
  // fragment-only builtins and never belong in a vertex module.
  EXPECT_NE(vertexFunctions.find("tgfxTransformPosition"), std::string::npos);
  EXPECT_EQ(vertexFunctions.find("tgfxApplyLuma"), std::string::npos);
  EXPECT_NE(functions.find("tgfxApplyLuma"), std::string::npos);
  EXPECT_EQ(functions.find("tgfxTransformPosition"), std::string::npos);
}

// The Decal border operators are only selected on devices without clamp-to-border sampling (WebGPU,
// WebGL, an ES device without the extension), none of which runs on the desktop lanes. Calling them
// directly pins that their bodies still reach the assembled stage and keep the transparent-border
// math; the sampling selection itself is pinned by TiledTextureSamplingTest.
TEST(ProgramAssemblerTest, PullsTheTiledBorderOperatorsIntoTheFragmentStage) {
  const TextDialect* dialect = BundleDialect();
  if (dialect == nullptr) {
    GTEST_SKIP() << "the embedded bundle carries neither a GLSL nor a WGSL section";
  }
  ProgramIRBuilder builder = {};
  builder.SetStage(ShaderStage::Fragment);
  const auto zero = builder.CreateConstant(0.0f);
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {one, zero, zero, zero});
  const auto error = builder.CreateConstant(0.5f);
  const auto subset = builder.CreateConstruct(SLType::Float4, {zero, zero, one, one});
  const auto coord = builder.CreateConstruct(SLType::Float2, {error, error});
  const auto linearX = builder.CreateCall(OperatorID::TiledBorderLinearX, {color, error});
  const auto linearBoth =
      builder.CreateCall(OperatorID::TiledBorderLinearBoth, {linearX, error, error});
  const auto nearest =
      builder.CreateCall(OperatorID::TiledBorderNearestX, {linearBoth, coord, subset});
  builder.StoreColorOutput(nearest);
  ASSERT_FALSE(builder.Failed()) << builder.Failure();

  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string functions = {};
  std::string vertexFunctions = {};
  ASSERT_TRUE(ProgramAssembler().assemble(builder.IR(), *dialect, &vertexBody, &fragmentBody,
                                          &functions, &vertexFunctions));
  EXPECT_NE(functions.find("tgfxTiledBorderLinearX"), std::string::npos);
  EXPECT_NE(functions.find("tgfxTiledBorderLinearBoth"), std::string::npos);
  EXPECT_NE(functions.find("tgfxTiledBorderNearestX"), std::string::npos);
  EXPECT_NE(functions.find("mix("), std::string::npos)
      << "the linear border must fade the texel toward the transparent border color";
  EXPECT_NE(functions.find("floor("), std::string::npos)
      << "the nearest border must snap the coordinate to a texel";
  EXPECT_NE(fragmentBody.find("tgfxTiledBorderNearestX("), std::string::npos);
}

}  // namespace tgfx
