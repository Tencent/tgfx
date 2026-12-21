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

#pragma once

#include <algorithm>
#include <memory>
#include <vector>
#include "gpu/ShaderBindingContract.h"
#include "gpu/emit/OpValue.h"
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/ir/StageDeclarations.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/printers/WGSLDialect.h"
#include "gtest/gtest.h"

namespace tgfx {

// Prints one program's fragment body in the GLSL spelling the desktop tests dump with. A body the
// printer cannot spell prints nothing here.
inline std::string PrintFragmentBody(const ProgramIR& program) {
  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string error = {};
  if (!ProgramBodyPrinter::Print(program, GLSLPrinter::Dialect(false), &vertexBody, &fragmentBody,
                                 &error)) {
    return {};
  }
  return fragmentBody;
}

inline std::string PrintFragmentBody(const ProgramIR& program, const TextDialect& dialect) {
  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string error = {};
  if (!ProgramBodyPrinter::Print(program, dialect, &vertexBody, &fragmentBody, &error)) {
    return {};
  }
  return fragmentBody;
}

// Construct YUV from three independently computed channels.
inline std::unique_ptr<ProgramIRBuilder> MakeComponentWriteProgram() {
  auto builder = std::make_unique<ProgramIRBuilder>();
  auto rgb = builder->CreateConstruct(
      SLType::Float3,
      {builder->CreateConstant(0.f), builder->CreateConstant(1.f), builder->CreateConstant(2.f)});
  builder->StoreColorOutput(builder->CreateConstruct(
      SLType::Float4, {builder->CreateSwizzle(rgb, "x"), builder->CreateSwizzle(rgb, "y"),
                       builder->CreateSwizzle(rgb, "z"), builder->CreateSwizzle(rgb, "x")}));
  return builder;
}

// Two builds of one program that create the same independent sub-expressions in the opposite
// order. The operand positions and the node order are identical, so only the value ids differ.
// The builder cannot be copied or moved, so each build owns one and prints through it in place.
inline std::string PrintCreationOrderProgram(bool rightFirst) {
  ProgramIRBuilder builder = {};
  const auto zero = builder.CreateConstant(0.0f);
  ValueID left = INVALID_VALUE_ID;
  ValueID right = INVALID_VALUE_ID;
  if (rightFirst) {
    right = builder.CreateBinary(IRBinaryOp::Add, zero, zero);
    left = builder.CreateBinary(IRBinaryOp::Add, zero, zero);
  } else {
    left = builder.CreateBinary(IRBinaryOp::Add, zero, zero);
    right = builder.CreateBinary(IRBinaryOp::Add, zero, zero);
  }
  // Each operand is read twice, so both land in a local whatever their creation order.
  const auto pair = builder.CreateConstruct(SLType::Float2, {left, right});
  const auto swapped = builder.CreateConstruct(SLType::Float2, {right, left});
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {pair, swapped}));
  std::string error = {};
  EXPECT_TRUE(ValidateProgramIR(builder.IR(), &error)) << error;
  return PrintFragmentBody(builder.IR());
}

// The operands of the node that defines a value, in the stage's own list.
inline std::vector<ValueID> OperandsOfValue(const ProgramIRBuilder& builder, ValueID value) {
  const auto& program = builder.IR();
  const auto* node = program.NodeOf(value);
  if (node == nullptr) {
    return {};
  }
  const auto operands = OperandsOf(program.Stage(program.values[value].stage), *node);
  return {operands.begin(), operands.end()};
}

// A white vec4 constant, the value a color output is stored with when a case does not care about
// the color itself.
inline ValueID White(ProgramIRBuilder* builder) {
  const auto one = builder->CreateConstant(1.0f);
  return builder->CreateConstruct(SLType::Float4, {one, one, one, one});
}

// The same in black.
inline ValueID Black(ProgramIRBuilder* builder) {
  const auto zero = builder->CreateConstant(0.0f);
  return builder->CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
}

}  // namespace tgfx
