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
  const auto matrix =
      builder->CreateValue(SLType::Float3x3, Precision::High, IRValueKind::Local, "matrix");
  const auto position =
      builder->CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "position");
  const auto offset =
      builder->CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "offset");
  const auto transformed =
      builder->CreateCall(OperatorID::TransformPosition, {matrix, position, offset});
  const auto placed =
      builder->CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "placed");
  builder->Assign({placed}, transformed);

  builder->SetStage(ShaderStage::Fragment);
  const auto input =
      builder->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "inputColor");
  const auto luma = builder->CreateCall(
      OperatorID::Luma, {input, builder->CreateConstant(0.299f), builder->CreateConstant(0.587f),
                         builder->CreateConstant(0.114f)});
  const auto output =
      builder->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder->MarkStageRole(output, IRStageRole::FragmentOutput);
  builder->StoreOutput(output, luma);
}

}  // namespace

TEST(ProgramAssemblerTest, SplitsTheOperatorLibraryPerStage) {
  // The dialects whose sections this build's bundle carries; a build that embeds neither has
  // nothing to assemble here.
  const TextDialect* dialect = nullptr;
  if (ShaderLibraryBundle::Get().hasLanguage(ShaderLibraryLanguage::GLSL)) {
    dialect = &GLSLPrinter::Dialect(false);
  } else if (ShaderLibraryBundle::Get().hasLanguage(ShaderLibraryLanguage::WGSL)) {
    dialect = &WGSLDialect();
  }
  if (dialect == nullptr) {
    GTEST_SKIP() << "the embedded bundle carries neither a GLSL nor a WGSL section";
  }

  ProgramIRBuilder builder = {};
  BuildTwoStageProgram(&builder);
  ASSERT_FALSE(builder.Failed());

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

  if (dialect->needsSupportPrelude) {
    // The prelude carries the diagnostic directive the shell's own textureSample needs, so both
    // shells take it even when a shell embeds no operator.
    EXPECT_NE(functions.find("diagnostic(off, derivative_uniformity)"), std::string::npos);
    EXPECT_NE(vertexFunctions.find("diagnostic(off, derivative_uniformity)"), std::string::npos);
  }
}

}  // namespace tgfx
