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

#include <cstdlib>
#include <fstream>
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/spirv/SPIRVProgramBuilder.h"
#include "gpu/spirv/SPIRVWriter.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

void WriteIfRequested(const char* env, const std::vector<uint32_t>& words) {
  const auto* path = std::getenv(env);
  if (path == nullptr || *path == '\0') {
    return;
  }
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(words.data()),
            static_cast<std::streamsize>(words.size() * sizeof(uint32_t)));
}

int CountOpcode(const std::vector<uint32_t>& words, uint16_t opcode) {
  int count = 0;
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((instruction & 0xFFFFu) == opcode) {
      ++count;
    }
    index += wordCount;
  }
  return count;
}

// A vertex stage that reads one attribute, stores the clip-space position and a varying.
void BuildVertexStage(ProgramIRBuilder* vertex) {
  vertex->SetStage(ShaderStage::Vertex);
  const auto attribute = vertex->AddAttribute({"aPosition", SLType::Float2, Precision::High, 0});
  const auto varying = vertex->AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  const auto zero = vertex->CreateConstant(0.0f);
  const auto one = vertex->CreateConstant(1.0f);
  vertex->StorePosition(vertex->CreateConstruct(SLType::Float4, {attribute, zero, one}));
  vertex->StoreVarying(varying, vertex->CreateConstruct(SLType::Float4, {one, zero, zero, one}));
}

}  // namespace

TEST(SPIRVProgramBuilderTest, BuildsVertexAndFragmentModules) {
  ProgramIRBuilder vertex = {};
  BuildVertexStage(&vertex);

  ProgramIRBuilder fragment = {};
  const auto fragmentVarying =
      fragment.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  fragment.StoreColorOutput(fragmentVarying);

  SPIRVProgramModules modules = {};
  std::string error = {};
  ASSERT_TRUE(SPIRVProgramBuilder::Build(vertex.IR(), fragment.IR(), &modules, &error)) << error;
  EXPECT_FALSE(modules.vertex.empty());
  EXPECT_FALSE(modules.fragment.empty());
  EXPECT_EQ(modules.vertex[0], 0x07230203u);
  EXPECT_EQ(modules.fragment[0], 0x07230203u);
  EXPECT_TRUE(modules.layout.bindings().empty());
  WriteIfRequested("TGFX_SPIRV_VERTEX_OUT", modules.vertex);
  WriteIfRequested("TGFX_SPIRV_FRAGMENT_OUT", modules.fragment);
}

TEST(SPIRVProgramBuilderTest, BuildsFromOneStagedProgram) {
  ProgramIRBuilder program = {};
  BuildVertexStage(&program);
  program.SetStage(ShaderStage::Fragment);
  const auto varying = program.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  program.StoreColorOutput(varying);

  SPIRVProgramModules modules = {};
  std::string error = {};
  ASSERT_TRUE(SPIRVProgramBuilder::Build(program.IR(), &modules, &error)) << error;
  EXPECT_FALSE(modules.vertex.empty());
  EXPECT_FALSE(modules.fragment.empty());
  WriteIfRequested("TGFX_SPIRV_VERTEX_OUT", modules.vertex);
  WriteIfRequested("TGFX_SPIRV_FRAGMENT_OUT", modules.fragment);
}

// A value is emitted where its node stands, so an expression created before a loop and read both
// inside it and after it is emitted once and dominates every read.
TEST(SPIRVProgramBuilderTest, EmitsAnExpressionCreatedOutsideTheLoopOnce) {
  ProgramIRBuilder program = {};
  BuildVertexStage(&program);
  program.SetStage(ShaderStage::Fragment);
  const auto varying = program.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  const auto expression = program.CreateBinary(IRBinaryOp::Add, varying, varying);
  const auto slot = program.CreateSlot(SLType::Float4, "body");
  program.AssignSlot(slot, expression);
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(2), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    program.AssignSlot(slot, expression);
  }
  program.StoreColorOutput(expression);

  SPIRVProgramModules modules = {};
  std::string error = {};
  ASSERT_TRUE(SPIRVProgramBuilder::Build(program.IR(), &modules, &error)) << error;
  ASSERT_FALSE(modules.fragment.empty());
  EXPECT_EQ(CountOpcode(modules.fragment, spirv::OP_F_ADD), 1);
}

// A slot read as the loop's bound is a value, so the header compares against that value.
TEST(SPIRVProgramBuilderTest, CarriesASlotBoundThroughTheLoopHeader) {
  ProgramIRBuilder program = {};
  BuildVertexStage(&program);
  program.SetStage(ShaderStage::Fragment);
  const auto varying = program.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  const auto bound = program.CreateSlot(SLType::Int, "bound");
  program.AssignSlot(bound, program.CreateIntConstant(3));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(1), program.ReadSlot(bound),
                                    program.CreateIntConstant(1), "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
  }
  program.StoreColorOutput(varying);

  SPIRVProgramModules modules = {};
  std::string error = {};
  ASSERT_TRUE(SPIRVProgramBuilder::Build(program.IR(), &modules, &error)) << error;
  ASSERT_FALSE(modules.fragment.empty());
  EXPECT_EQ(CountOpcode(modules.fragment, spirv::OP_LOOP_MERGE), 1);
}

}  // namespace tgfx
