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

// A slot whose three components are written one by one and then read whole, followed by a color
// output: the YUV plane reader's shape. The components carry different constants, so the whole
// read has to rebuild the vector.
inline std::unique_ptr<ProgramIRBuilder> MakeComponentWriteProgram() {
  auto builder = std::make_unique<ProgramIRBuilder>();
  const auto yuv = builder->CreateSlot(SLType::Float3, "yuv");
  builder->AssignSlotComponent(yuv, SwizzleMask::X(), builder->CreateConstant(0.0f));
  builder->AssignSlotComponent(yuv, SwizzleMask::Y(), builder->CreateConstant(1.0f));
  builder->AssignSlotComponent(yuv, SwizzleMask::Z(), builder->CreateConstant(2.0f));
  const auto rgb = builder->ReadSlot(yuv);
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
  const auto a = builder.CreateSlot(SLType::Float, "a");
  const auto b = builder.CreateSlot(SLType::Float, "b");
  const auto c = builder.CreateSlot(SLType::Float, "c");
  const auto d = builder.CreateSlot(SLType::Float, "d");
  for (const auto slot : {a, b, c, d}) {
    builder.AssignSlot(slot, zero);
  }
  ValueID left = INVALID_VALUE_ID;
  ValueID right = INVALID_VALUE_ID;
  if (rightFirst) {
    right = builder.CreateBinary(IRBinaryOp::Add, builder.ReadSlot(c), builder.ReadSlot(d));
    left = builder.CreateBinary(IRBinaryOp::Add, builder.ReadSlot(a), builder.ReadSlot(b));
  } else {
    left = builder.CreateBinary(IRBinaryOp::Add, builder.ReadSlot(a), builder.ReadSlot(b));
    right = builder.CreateBinary(IRBinaryOp::Add, builder.ReadSlot(c), builder.ReadSlot(d));
  }
  // Each operand is read twice, so both land in a local whatever their creation order.
  const auto pair = builder.CreateConstruct(SLType::Float2, {left, right});
  const auto swapped = builder.CreateConstruct(SLType::Float2, {right, left});
  const auto first = builder.CreateSlot(SLType::Float2, "p");
  const auto second = builder.CreateSlot(SLType::Float2, "q");
  const auto one = builder.CreateConstant(1.0f);
  builder.AssignSlot(first, pair);
  builder.AssignSlot(second, swapped);
  builder.StoreColorOutput(builder.CreateConstruct(SLType::Float4, {left, left, left, one}));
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
