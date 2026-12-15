/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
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

#pragma once

#include <algorithm>
#include <memory>
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/OpValue.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/BodyPlanner.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/WGSLDialect.h"
#include "gtest/gtest.h"

namespace tgfx {

// Prints one program's fragment body in the GLSL spelling the desktop tests dump with. An item the
// printer cannot spell prints nothing here.
inline std::string PrintFragmentBody(const ProgramIR& program) {
  std::string vertexBody = {};
  std::string fragmentBody = {};
  if (!ProgramBodyPrinter::Print(program, GLSLPrinter::Dialect(false), &vertexBody,
                                 &fragmentBody)) {
    return {};
  }
  return fragmentBody;
}

inline std::string PrintFragmentBody(const ProgramIR& program, const TextDialect& dialect) {
  std::string vertexBody = {};
  std::string fragmentBody = {};
  if (!ProgramBodyPrinter::Print(program, dialect, &vertexBody, &fragmentBody)) {
    return {};
  }
  return fragmentBody;
}

// A declared vec3 whose yz components receive one vec2 source, followed by a color output.
inline std::unique_ptr<ProgramIRBuilder> MakeComponentStoreProgram() {
  auto builder = std::make_unique<ProgramIRBuilder>();
  const auto zero = builder->CreateConstant(0.0f);
  const auto yuv = builder->CreateValue(SLType::Float3, Precision::High, IRValueKind::Local, "yuv");
  builder->Assign({yuv}, builder->CreateConstruct(SLType::Float3, {zero, zero, zero}));
  const auto chroma =
      builder->CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "chroma");
  builder->Assign({chroma}, builder->CreateConstruct(SLType::Float2, {zero, zero}));
  SwizzleMask yz = {};
  if (!builder->Failed() && ParseSwizzleMask("yz", &yz)) {
    builder->Assign({yuv, yz}, chroma);
  } else {
    builder->MarkFailed("the component store test needs a yz selection");
  }
  const auto output =
      builder->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder->MarkStageRole(output, IRStageRole::FragmentOutput);
  builder->StoreOutput(output, builder->CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  return builder;
}

// Two builds of one program that create the same independent sub-expressions in the opposite
// order. The operand positions and the statement order are identical, so only the value ids differ.
// The builder cannot be copied or moved, so each build owns one and prints through it in place.
inline std::string PrintCreationOrderProgram(bool rightFirst) {
  ProgramIRBuilder builder = {};
  const auto a = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "a");
  const auto b = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "b");
  const auto c = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "c");
  const auto d = builder.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "d");
  const auto zero = builder.CreateConstant(0.0f);
  for (const auto value : {a, b, c, d}) {
    builder.Assign({value}, zero);
  }
  ValueID left = INVALID_VALUE_ID;
  ValueID right = INVALID_VALUE_ID;
  if (rightFirst) {
    right = builder.CreateBinary(IRBinaryOp::Add, c, d);
    left = builder.CreateBinary(IRBinaryOp::Add, a, b);
  } else {
    left = builder.CreateBinary(IRBinaryOp::Add, a, b);
    right = builder.CreateBinary(IRBinaryOp::Add, c, d);
  }
  // Each operand is read twice, so both land in a local whatever their creation order.
  const auto pair = builder.CreateConstruct(SLType::Float2, {left, right});
  const auto swapped = builder.CreateConstruct(SLType::Float2, {right, left});
  const auto first = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "p");
  const auto second = builder.CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, "q");
  const auto one = builder.CreateConstant(1.0f);
  const auto color = builder.CreateConstruct(SLType::Float4, {left, left, left, one});
  const auto output =
      builder.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "fragmentOutput");
  builder.MarkStageRole(output, IRStageRole::FragmentOutput);
  builder.Assign({first}, pair);
  builder.Assign({second}, swapped);
  builder.StoreOutput(output, color);
  std::string error = {};
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  return PrintFragmentBody(builder.IR());
}

}  // namespace tgfx
