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

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include "gpu/ShaderBindingContract.h"
#include "gpu/UniformLayout.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/spirv/SPIRVInterfaceLayout.h"
#include "gpu/spirv/SPIRVProgramBuilder.h"
#include "gpu/spirv/SPIRVShaderBuilder.h"
#include "gtest/gtest.h"
#if defined(TGFX_USE_VULKAN)
#include <cstring>
#include <memory>
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/GPU.h"
#include "tgfx/gpu/RenderPass.h"
#include "tgfx/gpu/RenderPipeline.h"
#include "tgfx/gpu/ShaderModule.h"
#include "tgfx/gpu/Texture.h"
#include "utils/ContextScope.h"
#endif

namespace tgfx {
namespace {

void WriteIfRequested(const std::vector<uint32_t>& words) {
  const auto* path = std::getenv("TGFX_SPIRV_OUT");
  if (path == nullptr || *path == '\0') {
    return;
  }
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char*>(words.data()),
            static_cast<std::streamsize>(words.size() * sizeof(uint32_t)));
  if (!out.good()) {
    ADD_FAILURE() << "TGFX_SPIRV_OUT names " << path << ", which could not be written";
  }
}

// Counts the OpDecorate instructions that carry the given decoration.
int CountDecorations(const std::vector<uint32_t>& words, uint32_t decoration) {
  int count = 0;
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((instruction & 0xFFFFu) == spirv::OP_DECORATE && wordCount >= 3 &&
        words[index + 2] == decoration) {
      ++count;
    }
    index += wordCount;
  }
  return count;
}

bool ContainsOpcode(const std::vector<uint32_t>& words, uint16_t opcode) {
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      return false;
    }
    if ((instruction & 0xFFFFu) == opcode) {
      return true;
    }
    index += wordCount;
  }
  return false;
}

// The SPIR-V id of the float constant carrying the given value, or 0 when the module has none.
uint32_t FindFloatConstantId(const std::vector<uint32_t>& words, float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((instruction & 0xFFFFu) == spirv::OP_CONSTANT && wordCount == 4 &&
        words[index + 3] == bits) {
      return words[index + 2];
    }
    index += wordCount;
  }
  return 0;
}

// The operands of the first instruction with the given opcode, past its result type and result id.
bool FindInstructionOperands(const std::vector<uint32_t>& words, uint16_t opcode,
                             std::vector<uint32_t>* operands) {
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((instruction & 0xFFFFu) == opcode) {
      operands->assign(words.begin() + static_cast<std::ptrdiff_t>(index) + 3,
                       words.begin() + static_cast<std::ptrdiff_t>(index + wordCount));
      return true;
    }
    index += wordCount;
  }
  return false;
}

// The operands of every instruction with the given opcode, each past its result type and result id.
std::vector<std::vector<uint32_t>> FindAllInstructionOperands(const std::vector<uint32_t>& words,
                                                              uint16_t opcode) {
  std::vector<std::vector<uint32_t>> all = {};
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((instruction & 0xFFFFu) == opcode) {
      all.emplace_back(words.begin() + static_cast<std::ptrdiff_t>(index) + 3,
                       words.begin() + static_cast<std::ptrdiff_t>(index + wordCount));
    }
    index += wordCount;
  }
  return all;
}

// Whether an id is the result of an instruction with the given opcode. The result id is the second
// operand for the opcodes these tests inspect (OpLoad, OpVariable, OpAccessChain and OpPhi).
bool IsResultOfOpcode(const std::vector<uint32_t>& words, uint32_t id, uint16_t opcode) {
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((instruction & 0xFFFFu) == opcode && wordCount >= 3 && words[index + 2] == id) {
      return true;
    }
    index += wordCount;
  }
  return false;
}

// Begins the builder, emits the stage's node list and returns the finished module.

// Counts the instructions of one opcode, and collects the extended-instruction numbers an
// OpExtInst carries.

// Counts the instructions of one opcode.
int CountOpcode(const std::vector<uint32_t>& words, uint16_t opcode) {
  int count = 0;
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    if (static_cast<uint16_t>(instruction & 0xFFFFu) == opcode) {
      ++count;
    }
    index += wordCount;
  }
  return count;
}

struct InstructionScan {
  int imports = 0;
  int extInst = 0;
  int negate = 0;
  int compositeExtract = 0;
  int vectorShuffle = 0;
  int compositeConstruct = 0;
  std::vector<uint32_t> extInstructions = {};
};

InstructionScan ScanInstructions(const std::vector<uint32_t>& words) {
  InstructionScan scan = {};
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    const auto opcode = static_cast<uint16_t>(instruction & 0xFFFFu);
    switch (opcode) {
      case spirv::OP_EXT_INST_IMPORT:
        ++scan.imports;
        break;
      case spirv::OP_EXT_INST:
        ++scan.extInst;
        // OpExtInst carries the result type, the result, the imported set and the instruction
        // number before its operands.
        if (wordCount >= 5) {
          scan.extInstructions.push_back(words[index + 4]);
        }
        break;
      case spirv::OP_F_NEGATE:
        ++scan.negate;
        break;
      case spirv::OP_COMPOSITE_EXTRACT:
        ++scan.compositeExtract;
        break;
      case spirv::OP_VECTOR_SHUFFLE:
        ++scan.vectorShuffle;
        break;
      case spirv::OP_COMPOSITE_CONSTRUCT:
        ++scan.compositeConstruct;
        break;
      default:
        break;
    }
    index += wordCount;
  }
  return scan;
}

std::vector<uint32_t> BuildStage(SPIRVShaderBuilder* builder, const ProgramIR& program,
                                 ShaderStage stage, std::string* error, bool* ok) {
  *ok = builder->Begin(error) && builder->EmitStage(program, stage, error);
  if (!*ok) {
    return {};
  }
  auto words = builder->Finish(error);
  *ok = !words.empty();
  return words;
}

// Whether every OpBranchConditional is preceded by an OpSelectionMerge or an OpLoopMerge in its
// block, the structured-control-flow rule a conditional branch has to follow.
bool ConditionalsAreStructured(const std::vector<uint32_t>& words) {
  uint16_t previousOpcode = 0;
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    const auto opcode = static_cast<uint16_t>(instruction & 0xFFFFu);
    if (opcode == spirv::OP_LABEL) {
      previousOpcode = 0;
    } else {
      if (opcode == spirv::OP_BRANCH_CONDITIONAL && previousOpcode != spirv::OP_SELECTION_MERGE &&
          previousOpcode != spirv::OP_LOOP_MERGE) {
        return false;
      }
      previousOpcode = opcode;
    }
    index += wordCount;
  }
  return true;
}

}  // namespace

TEST(SPIRVShaderBuilderTest, EmitsConstantsConstructAndStore) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto color = program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  program.StoreColorOutput(color);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  WriteIfRequested(words);

  EXPECT_EQ(words[0], 0x07230203u);
  EXPECT_EQ(words[1], 0x00010000u);
  EXPECT_GT(words[3], 5u);
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_ENTRY_POINT));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_FUNCTION));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_FUNCTION_END));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_STORE));
}

TEST(SPIRVShaderBuilderTest, EmitsSwizzleAndBinary) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto color = program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  const auto rgb = program.CreateSwizzle(color, "rgb");
  const auto doubled = program.CreateBinary(IRBinaryOp::Mul, rgb, rgb);
  program.StoreColorOutput(program.CreateConstruct(SLType::Float4, {doubled, zero}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_VECTOR_SHUFFLE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_MUL));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_COMPOSITE_CONSTRUCT));
}

// Both orders of a matrix-scalar product lower to the one form SPIR-V carries:
// OpMatrixTimesScalar takes the matrix first and the scalar second, so the IR's `scalar * matrix`
// swaps its operands instead of emitting an instruction whose operand order is invalid. The IR
// allows the textual order the shaders print, so the builder has to lower it.
TEST(SPIRVShaderBuilderTest, EmitsMatrixTimesScalarForBothOrders) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  const auto scalar = program.CreateConstant(2.0f);
  const auto matrix = program.CreateConstruct(SLType::Float3x3,
                                              {one, zero, zero, zero, one, zero, zero, zero, one});
  const auto vec = program.CreateConstruct(SLType::Float3, {zero, zero, one});
  const auto matrixFirst = program.CreateBinary(IRBinaryOp::Mul, matrix, scalar);
  const auto scalarFirst = program.CreateBinary(IRBinaryOp::Mul, scalar, matrix);
  ASSERT_NE(matrixFirst, INVALID_VALUE_ID);
  ASSERT_NE(scalarFirst, INVALID_VALUE_ID);
  EXPECT_EQ(program.IR().values[matrixFirst].type, SLType::Float3x3);
  EXPECT_EQ(program.IR().values[scalarFirst].type, SLType::Float3x3);
  const auto matrixProduct = program.CreateBinary(IRBinaryOp::Mul, matrixFirst, vec);
  const auto scalarProduct = program.CreateBinary(IRBinaryOp::Mul, scalarFirst, vec);
  ASSERT_NE(matrixProduct, INVALID_VALUE_ID);
  ASSERT_NE(scalarProduct, INVALID_VALUE_ID);
  program.StoreColorOutput(program.CreateConstruct(
      SLType::Float4, {program.CreateSwizzle(matrixProduct, "x"),
                       program.CreateSwizzle(scalarProduct, "x"), zero, zero}));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  const auto scalarId = FindFloatConstantId(words, 2.0f);
  ASSERT_NE(scalarId, 0u);
  const auto products = FindAllInstructionOperands(words, spirv::OP_MATRIX_TIMES_SCALAR);
  ASSERT_EQ(products.size(), 2u);
  ASSERT_EQ(products[0].size(), 2u);
  ASSERT_EQ(products[1].size(), 2u);
  const auto matrixId = products[0][0];
  EXPECT_NE(matrixId, scalarId) << "the matrix times scalar form takes the matrix first";
  EXPECT_EQ(products[0][1], scalarId);
  EXPECT_EQ(products[1][0], matrixId) << "scalar times matrix swaps to matrix times scalar";
  EXPECT_EQ(products[1][1], scalarId);
}

TEST(SPIRVShaderBuilderTest, OrdersMinAndMaxOperandsLikeGLSL) {
  // GLSL min(a, b) yields b when b < a and a otherwise; max(a, b) mirrors it with >. Which operand
  // comes out is observable when the two compare equal (the signed zeros), so the module has to
  // read (b, a) in both the comparison and the select instead of mirroring the pair.
  struct Case {
    IRBinaryOp op;
    uint16_t comparisonOpcode;
    const char* name;
  };
  const Case cases[] = {{IRBinaryOp::Min, spirv::OP_F_ORD_LESS_THAN, "min"},
                        {IRBinaryOp::Max, spirv::OP_F_ORD_GREATER_THAN, "max"}};
  for (const auto& testCase : cases) {
    ProgramIRBuilder program = {};
    const auto one = program.CreateConstant(1.0f);
    const auto two = program.CreateConstant(2.0f);
    const auto picked = program.CreateBinary(testCase.op, one, two);
    const auto zero = program.CreateConstant(0.0f);
    program.StoreColorOutput(program.CreateConstruct(SLType::Float4, {picked, zero, zero, zero}));

    SPIRVShaderBuilder builder(ShaderStage::Fragment);
    std::string error = {};
    bool ok = false;
    const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
    ASSERT_TRUE(ok) << error;

    const auto oneId = FindFloatConstantId(words, 1.0f);
    const auto twoId = FindFloatConstantId(words, 2.0f);
    ASSERT_NE(oneId, 0u) << testCase.name;
    ASSERT_NE(twoId, 0u) << testCase.name;

    std::vector<uint32_t> operands = {};
    ASSERT_TRUE(FindInstructionOperands(words, testCase.comparisonOpcode, &operands))
        << testCase.name;
    ASSERT_EQ(operands.size(), 2u) << testCase.name;
    EXPECT_EQ(operands[0], twoId) << testCase.name << " compares the second operand first";
    EXPECT_EQ(operands[1], oneId) << testCase.name;

    operands.clear();
    ASSERT_TRUE(FindInstructionOperands(words, spirv::OP_SELECT, &operands)) << testCase.name;
    ASSERT_EQ(operands.size(), 3u) << testCase.name;
    EXPECT_EQ(operands[1], twoId) << testCase.name << " selects the second operand when it wins";
    EXPECT_EQ(operands[2], oneId) << testCase.name;
  }
}

TEST(SPIRVShaderBuilderTest, EmitsBuiltinFragCoord) {
  ProgramIRBuilder program = {};
  const auto fragCoord = program.CreateBuiltin(IRBuiltin::FragCoord);
  const auto xy = program.CreateSwizzle(fragCoord, "xy");
  const auto zero = program.CreateConstant(0.0f);
  program.StoreColorOutput(program.CreateConstruct(SLType::Float4, {xy, zero, zero}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  WriteIfRequested(words);

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_VARIABLE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOAD));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_VECTOR_SHUFFLE));
}

// A slot a loop carries is one phi in the header and one phi in the exit block: no variable and
// no load stands between the body and the value.
TEST(SPIRVShaderBuilderTest, EmitsALoopArgumentAndResultAsPhis) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto slot = program.CreateSlot(SLType::Float4, "sum");
  program.AssignSlot(slot, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(3), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    program.AssignSlot(slot, program.CreateBinary(IRBinaryOp::Add, program.ReadSlot(slot),
                                                  program.CreateConstruct(
                                                      SLType::Float4, {zero, zero, zero, zero})));
  }
  program.StoreColorOutput(program.ReadSlot(slot));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  WriteIfRequested(words);

  // The counter, the loop argument and the loop result are three phis.
  const auto phis = FindAllInstructionOperands(words, spirv::OP_PHI);
  EXPECT_EQ(phis.size(), 3u);
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOOP_MERGE));
}

TEST(SPIRVShaderBuilderTest, EmitsTextureSample) {
  ProgramIRBuilder program = {};
  const auto sampler = program.AddSampler({"TextureSampler_0", SLType::Texture2DSampler, 0});
  const auto zero = program.CreateConstant(0.0f);
  const auto coord = program.CreateConstruct(SLType::Float2, {zero, zero});
  const auto sample = program.CreateTextureSample(sampler, coord, "textureColor");
  program.StoreColorOutput(sample);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  WriteIfRequested(words);

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_IMAGE_SAMPLE_IMPLICIT_LOD));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_VARIABLE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_DECORATE));
}

TEST(SPIRVShaderBuilderTest, NamesTheSamplerTypeTheVulkanPathCannotSample) {
  ProgramIRBuilder program = {};
  const auto sampler = program.AddSampler({"RectSampler", SLType::Texture2DRectSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  const auto zero = program.CreateConstant(0.0f);
  const auto coord = program.CreateConstruct(SLType::Float2, {zero, zero});
  const auto sample = program.CreateTextureSample(sampler, coord, "rectColor");
  ASSERT_NE(sample, INVALID_VALUE_ID);
  program.StoreColorOutput(sample);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  EXPECT_FALSE(builder.EmitStage(program.IR(), ShaderStage::Fragment, &error));
  EXPECT_NE(error.find("sampler2DRect"), std::string::npos) << error;
}

TEST(SPIRVShaderBuilderTest, EmitsUniformBlockLoad) {
  ProgramIRBuilder program = {};
  const auto uniform =
      program.AddUniform({"Color", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  program.StoreColorOutput(uniform);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  WriteIfRequested(words);

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_TYPE_STRUCT));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_MEMBER_DECORATE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_ACCESS_CHAIN));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOAD));
}

// The SPIR-V uniform block pins every member offset to the IR's std140 placement and every matrix's
// column stride to the layout table's alignment. This is the one backend whose layout a test can
// read back without a driver, and it is also the place where a second hard-coded stride would show.
TEST(SPIRVShaderBuilderTest, PinsMemberOffsetsToTheLayoutTable) {
  ProgramIRBuilder program = {};
  const auto alpha =
      program.AddUniform({"alpha", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  ASSERT_NE(alpha, INVALID_VALUE_ID);
  ASSERT_NE(program.AddUniform({"beta", SLType::Float3, Precision::High, ShaderStage::Fragment, 1}),
            INVALID_VALUE_ID);
  ASSERT_NE(
      program.AddUniform({"matrix", SLType::Float3x3, Precision::High, ShaderStage::Fragment, 1}),
      INVALID_VALUE_ID);
  ASSERT_NE(program.AddUniform({"tail", SLType::Float4, Precision::High, ShaderStage::Fragment, 1}),
            INVALID_VALUE_ID);
  ASSERT_NE(
      program.AddUniform({"kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 2}),
      INVALID_VALUE_ID);
  // Referencing one member makes the builder emit the uniform block itself.
  program.StoreColorOutput(alpha);
  ASSERT_FALSE(program.Failed()) << program.Failure();
  const auto& uniforms = program.IR().interface.uniforms;
  ASSERT_EQ(uniforms.size(), 5u);
  EXPECT_EQ(uniforms[0].offset, 0u);
  EXPECT_EQ(uniforms[1].offset, 16u);
  EXPECT_EQ(uniforms[2].offset, 32u);
  EXPECT_EQ(uniforms[3].offset, 80u);
  EXPECT_EQ(uniforms[4].offset, 96u);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  // OpMemberDecorate carries no result type or result id, so the helpers that skip those two words
  // cannot read it: scan the instruction directly, [target, member, decoration, value].
  std::vector<std::pair<uint32_t, uint32_t>> offsets = {};
  std::vector<std::pair<uint32_t, uint32_t>> matrixStrides = {};
  for (size_t index = 5; index < words.size();) {
    const auto instruction = words[index];
    const auto wordCount = instruction >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((instruction & 0xFFFFu) == spirv::OP_MEMBER_DECORATE && wordCount == 5) {
      const auto decoration = words[index + 3];
      if (decoration == spirv::DECORATION_OFFSET) {
        offsets.emplace_back(words[index + 2], words[index + 4]);
      } else if (decoration == spirv::DECORATION_MATRIX_STRIDE) {
        matrixStrides.emplace_back(words[index + 2], words[index + 4]);
      }
    }
    index += wordCount;
  }
  ASSERT_EQ(offsets.size(), 5u);
  for (size_t k = 0; k < offsets.size(); ++k) {
    EXPECT_EQ(offsets[k].first, static_cast<uint32_t>(k));
    EXPECT_EQ(offsets[k].second, uniforms[k].offset);
  }
  ASSERT_EQ(matrixStrides.size(), 1u);
  EXPECT_EQ(matrixStrides[0].first, 2u);
  EXPECT_EQ(matrixStrides[0].second, Std140LayoutOf(SLType::Float3x3).alignment);
}

TEST(SPIRVShaderBuilderTest, RejectsAWholeArrayUniformRead) {
  ProgramIRBuilder program = {};
  const auto kernel =
      program.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 17});
  // Storing the array as a whole leaves a pointer to the whole array, not to one element.
  program.StoreColorOutput(kernel);
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  EXPECT_FALSE(builder.EmitStage(program.IR(), ShaderStage::Fragment, &error));
  EXPECT_NE(error.find("through an index"), std::string::npos) << error;
}

TEST(SPIRVShaderBuilderTest, EmitsAnIndexAccessChain) {
  ProgramIRBuilder program = {};
  const auto kernel =
      program.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  const auto element = program.Index(kernel, program.CreateIntConstant(2));
  ASSERT_NE(element, INVALID_VALUE_ID);
  program.StoreColorOutput(element);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  WriteIfRequested(words);

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_TYPE_ARRAY));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_ACCESS_CHAIN));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOAD));
}

// A loop counter is a value, so the access chain takes its phi result directly instead of a
// pointer the chain would have to load first.
TEST(SPIRVShaderBuilderTest, IndexesAnArrayWithTheLoopCounterValue) {
  ProgramIRBuilder program = {};
  const auto kernel =
      program.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  const auto zero = program.CreateConstant(0.0f);
  const auto sum = program.CreateSlot(SLType::Float4, "sum");
  program.AssignSlot(sum, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(3), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    program.AssignSlot(sum, program.Index(kernel, loop.counter()));
  }
  program.StoreColorOutput(program.ReadSlot(sum));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  std::vector<uint32_t> operands = {};
  ASSERT_TRUE(FindInstructionOperands(words, spirv::OP_ACCESS_CHAIN, &operands));
  ASSERT_FALSE(operands.empty());
  EXPECT_TRUE(IsResultOfOpcode(words, operands.back(), spirv::OP_PHI))
      << "the access chain must take the counter's value, not a pointer";
}

TEST(SPIRVShaderBuilderTest, ReloadsASamplerForEveryRead) {
  ProgramIRBuilder program = {};
  const auto sampler = program.AddSampler({"TextureSampler_0", SLType::Texture2DSampler, 0});
  const auto zero = program.CreateConstant(0.0f);
  const auto coord = program.CreateConstruct(SLType::Float2, {zero, zero});
  const auto sum = program.CreateSlot(SLType::Float4, "sum");
  program.AssignSlot(sum, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(1), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    program.AssignSlot(sum, program.CreateTextureSample(sampler, coord, "loopSample"));
  }
  program.StoreColorOutput(program.CreateTextureSample(sampler, coord, "afterSample"));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  const auto samples = FindAllInstructionOperands(words, spirv::OP_IMAGE_SAMPLE_IMPLICIT_LOD);
  ASSERT_EQ(samples.size(), 2u);
  ASSERT_FALSE(samples[0].empty());
  ASSERT_FALSE(samples[1].empty());
  EXPECT_NE(samples[0][0], samples[1][0])
      << "the read after the loop must not reuse a sampled-image load minted inside it";
  EXPECT_TRUE(IsResultOfOpcode(words, samples[0][0], spirv::OP_LOAD));
  EXPECT_TRUE(IsResultOfOpcode(words, samples[1][0], spirv::OP_LOAD));
}

TEST(SPIRVShaderBuilderTest, EmitsAConditionalDiscard) {
  ProgramIRBuilder program = {};
  program.CreateDiscardWhen(program.CreateConstant(1.0f));
  const auto zero = program.CreateConstant(0.0f);
  program.StoreColorOutput(program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_ORD_GREATER_THAN));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_SELECTION_MERGE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_BRANCH_CONDITIONAL));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_KILL));
}

// A branch is a structured selection: the not-equal test, the merge the body continues into and
// the merge block itself, with the merge value's phi in the merge block.
TEST(SPIRVShaderBuilderTest, EmitsABranchWithAMergePhi) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  const auto color = program.CreateSlot(SLType::Float4, "color");
  program.AssignSlot(color, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::IfScope branch(&program, IRConditionOp::NotEqual, one, zero);
    ASSERT_TRUE(branch.opened());
    program.AssignSlot(color, program.CreateConstruct(SLType::Float4, {one, one, one, one}));
  }
  program.StoreColorOutput(program.ReadSlot(color));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_UNORD_NOT_EQUAL));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_SELECTION_MERGE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_BRANCH_CONDITIONAL));
  // The merge value is the only phi of a branch with one changed slot.
  const auto phis = FindAllInstructionOperands(words, spirv::OP_PHI);
  ASSERT_EQ(phis.size(), 1u);
  // Its two incoming pairs name the block the branch was entered from and the block the body
  // ended in.
  EXPECT_EQ(phis[0].size(), 4u);
}

// An integer test compares with the integer opcode.
TEST(SPIRVShaderBuilderTest, ComparesIntegerBranchTestsWithTheIntegerOpcode) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateIntConstant(0);
  const auto one = program.CreateIntConstant(1);
  {
    ProgramIRBuilder::IfScope branch(&program, IRConditionOp::NotEqual, one, zero);
    ASSERT_TRUE(branch.opened());
    program.CreateDiscardWhen(program.CreateConstant(1.0f));
  }
  const auto floatZero = program.CreateConstant(0.0f);
  program.StoreColorOutput(
      program.CreateConstruct(SLType::Float4, {floatZero, floatZero, floatZero, floatZero}));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_I_NOT_EQUAL));
  EXPECT_FALSE(ContainsOpcode(words, spirv::OP_F_UNORD_NOT_EQUAL));
}

TEST(SPIRVShaderBuilderTest, EmitsAConditionalBreak) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto sum = program.CreateSlot(SLType::Float4, "sum");
  program.AssignSlot(sum, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(3), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    program.CreateBreakWhen(zero);
  }
  program.StoreColorOutput(program.ReadSlot(sum));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOOP_MERGE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_ORD_GREATER_THAN));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_BRANCH_CONDITIONAL));
}

// A loop with a break has one more way out than the guard, so the result phi carries the header's
// value and what the break left behind.
TEST(SPIRVShaderBuilderTest, EmitsAResultPhiWithTheBreakEdge) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto sum = program.CreateSlot(SLType::Float4, "sum");
  program.AssignSlot(sum, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(3), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    program.CreateBreakWhen(program.CreateSwizzle(program.ReadSlot(sum), "x"));
    program.AssignSlot(sum, program.CreateBinary(
                                IRBinaryOp::Add, program.ReadSlot(sum),
                                program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero})));
  }
  program.StoreColorOutput(program.ReadSlot(sum));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  const auto phis = FindAllInstructionOperands(words, spirv::OP_PHI);
  ASSERT_EQ(phis.size(), 3u);
  // The result phi is the last one: header edge plus break edge.
  EXPECT_EQ(phis.back().size(), 4u);
}

// An import whose module the bundle never carried used to declare the function anyway, so the
// module shipped with an unresolved import and no definition. The named-parameter shape this test
// used to read back from that declaration is covered by OpSignatureTest, which compares the
// manifest against the scanned GLSL signature.
TEST(SPIRVShaderBuilderTest, RejectsAnOperatorWithoutAModuleImage) {
  const auto* desc = FindOperator(OperatorID::KernelWeight);
  ASSERT_NE(desc, nullptr);
  OperatorArtifact artifact = {};
  artifact.id = OperatorID::KernelWeight;

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  EXPECT_EQ(builder.ImportFunction(*desc, artifact, &error), 0u);
  EXPECT_NE(error.find("no SPIR-V image"), std::string::npos);
}

TEST(SPIRVShaderBuilderTest, EmitsVertexPosition) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Vertex);
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  program.StorePosition(program.CreateConstruct(SLType::Float4, {zero, zero, zero, one}));

  SPIRVVertexShaderBuilder builder;
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Vertex, &error, &ok);
  ASSERT_TRUE(ok) << error;
  WriteIfRequested(words);

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_ENTRY_POINT));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_DECORATE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_STORE));
}

// The flat flag travels in the interface, and every backend has to spell it: GLSL writes
// "flat out", Metal writes [[flat]], WGSL writes @interpolate(flat). A SPIR-V module that leaves the
// decoration out interpolates the value instead, so the two stages disagree with the other backends
// without any diagnostic.
TEST(SPIRVShaderBuilderTest, EmitsFlatDecorationForFlatVaryings) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Vertex);
  const auto flatVarying = program.AddVarying({"vFlat", SLType::Float4, Precision::High, 0, true});
  const auto smoothVarying =
      program.AddVarying({"vSmooth", SLType::Float4, Precision::High, 0, false});
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  const auto color = program.CreateConstruct(SLType::Float4, {one, zero, zero, one});
  program.StorePosition(program.CreateConstruct(SLType::Float4, {zero, zero, zero, one}));
  program.StoreVarying(flatVarying, color);
  program.StoreVarying(smoothVarying, color);
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVVertexShaderBuilder builder;
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Vertex, &error, &ok);
  ASSERT_TRUE(ok) << error;

  EXPECT_EQ(CountDecorations(words, spirv::DECORATION_FLAT), 1);
  EXPECT_EQ(CountDecorations(words, spirv::DECORATION_LOCATION), 2);
}

TEST(SPIRVShaderBuilderTest, RejectsAnOperatorWithoutABundle) {
  ProgramIRBuilder program = {};
  const auto one = program.CreateConstant(1.0f);
  const auto input = program.CreateConstruct(SLType::Float4, {one, one, one, one});
  const auto result = program.CreateCall(OperatorID::Luma, {input, one, one, one});
  ASSERT_NE(result, INVALID_VALUE_ID);
  program.StoreColorOutput(result);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  EXPECT_FALSE(builder.EmitStage(program.IR(), ShaderStage::Fragment, &error));
  EXPECT_FALSE(error.empty());
}

#if defined(TGFX_USE_VULKAN)
namespace {

std::vector<uint8_t> WordsToBytes(const std::vector<uint32_t>& words) {
  std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
  std::memcpy(bytes.data(), words.data(), bytes.size());
  return bytes;
}

std::shared_ptr<ShaderModule> MakeAttributeVertexModule(GPU* gpu, std::string* error) {
  ProgramIRBuilder program = {};
  // An attribute belongs to the vertex stage whatever stage is emitting, so the vertex reads below
  // must run with the vertex stage current or the cross-stage check rejects them.
  program.SetStage(ShaderStage::Vertex);
  const auto positionAttr = program.AddAttribute({"aPosition", SLType::Float2, Precision::High, 0});
  const auto varying = program.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  program.StorePosition(program.CreateConstruct(SLType::Float4, {positionAttr, zero, one}));
  program.StoreVarying(varying, program.CreateConstruct(SLType::Float4, {one, zero, zero, one}));

  SPIRVVertexShaderBuilder builder;
  if (!builder.Begin(error) || !builder.EmitStage(program.IR(), ShaderStage::Vertex, error)) {
    return nullptr;
  }
  const auto words = builder.Finish(error);
  if (words.empty()) {
    return nullptr;
  }
  ShaderModuleDescriptor descriptor = {};
  descriptor.format = ShaderCodeFormat::SPIRV;
  descriptor.stage = ShaderStage::Vertex;
  descriptor.binaryData = WordsToBytes(words);
  return gpu->createShaderModule(descriptor);
}

std::shared_ptr<RenderPipeline> MakeSamplerPipeline(GPU* gpu, unsigned logicalBinding,
                                                    std::string* error) {
  auto vertexModule = MakeAttributeVertexModule(gpu, error);
  if (vertexModule == nullptr) {
    return nullptr;
  }
  ProgramIRBuilder fragmentProgram = {};
  fragmentProgram.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  const auto sampler =
      fragmentProgram.AddSampler({"TextureSampler_0", SLType::Texture2DSampler, 0});
  const auto zero = fragmentProgram.CreateConstant(0.0f);
  const auto coord = fragmentProgram.CreateConstruct(SLType::Float2, {zero, zero});
  fragmentProgram.StoreColorOutput(
      fragmentProgram.CreateTextureSample(sampler, coord, "textureColor"));

  SPIRVFragmentShaderBuilder fragmentBuilder;
  if (!fragmentBuilder.Begin(error) ||
      !fragmentBuilder.EmitStage(fragmentProgram.IR(), ShaderStage::Fragment, error)) {
    return nullptr;
  }
  const auto fragmentWords = fragmentBuilder.Finish(error);
  if (fragmentWords.empty()) {
    return nullptr;
  }
  ShaderModuleDescriptor fragmentDescriptor = {};
  fragmentDescriptor.format = ShaderCodeFormat::SPIRV;
  fragmentDescriptor.stage = ShaderStage::Fragment;
  fragmentDescriptor.binaryData = WordsToBytes(fragmentWords);
  auto fragmentModule = gpu->createShaderModule(fragmentDescriptor);
  if (fragmentModule == nullptr) {
    return nullptr;
  }

  SPIRVInterfaceLayout interface = {};
  if (!interface.Build(fragmentProgram.IR().interface, error)) {
    return nullptr;
  }
  BindingLayout bindingLayout = {};
  if (!interface.BuildBindingLayout(&bindingLayout, error) ||
      bindingLayout.textureSamplers.size() != 1) {
    return nullptr;
  }
  bindingLayout.textureSamplers[0].binding = logicalBinding;

  RenderPipelineDescriptor pipelineDescriptor = {};
  Attribute positionAttribute = {"aPosition", VertexFormat::Float2};
  pipelineDescriptor.vertex.bufferLayouts = {VertexBufferLayout({positionAttribute})};
  pipelineDescriptor.vertex.module = vertexModule;
  pipelineDescriptor.fragment.module = fragmentModule;
  pipelineDescriptor.fragment.colorAttachments.push_back({});
  pipelineDescriptor.layout = bindingLayout;
  return gpu->createRenderPipeline(pipelineDescriptor);
}

bool DrawSamplerPipeline(GPU* gpu, Context* context,
                         const std::shared_ptr<RenderPipeline>& pipeline,
                         const std::shared_ptr<Texture>& texture,
                         const std::shared_ptr<Sampler>& sampler, unsigned logicalBinding,
                         PMColor clearColor, uint32_t* centerPixel) {
  struct Vertex {
    float x;
    float y;
  };
  const Vertex vertices[] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, 1.0f}};
  auto vertexBuffer = gpu->createBuffer(sizeof(vertices), GPUBufferUsage::VERTEX);
  if (vertexBuffer == nullptr) {
    return false;
  }
  auto* mapped = static_cast<Vertex*>(vertexBuffer->map());
  if (mapped == nullptr) {
    return false;
  }
  std::memcpy(mapped, vertices, sizeof(vertices));
  vertexBuffer->unmap();

  constexpr int SIZE = 8;
  TextureDescriptor renderTextureDescriptor(
      SIZE, SIZE, PixelFormat::RGBA_8888, false, 1,
      TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto renderTexture = gpu->createTexture(renderTextureDescriptor);
  if (renderTexture == nullptr) {
    return false;
  }
  auto encoder = gpu->createCommandEncoder();
  if (encoder == nullptr) {
    return false;
  }
  RenderPassDescriptor renderPassDescriptor(renderTexture, LoadAction::Clear, StoreAction::Store,
                                            clearColor);
  auto renderPass = encoder->beginRenderPass(renderPassDescriptor);
  if (renderPass == nullptr) {
    return false;
  }
  renderPass->setPipeline(pipeline);
  renderPass->setVertexBuffer(0, vertexBuffer);
  if (texture != nullptr && sampler != nullptr) {
    renderPass->setTexture(logicalBinding, texture, sampler);
  }
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->end();
  auto commandBuffer = encoder->finish();
  if (commandBuffer == nullptr) {
    return false;
  }
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  auto surface =
      Surface::MakeFrom(context, renderTexture->getBackendTexture(), ImageOrigin::TopLeft);
  if (surface == nullptr) {
    return false;
  }
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  return surface->readPixels(info, centerPixel, SIZE / 2, SIZE / 2);
}

}  // namespace

TEST(SPIRVShaderBuilderTest, VulkanAcceptsGeneratedModules) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  if (context->backend() != Backend::Vulkan) {
    GTEST_SKIP() << "the Vulkan backend is not active";
  }
  auto* gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Vertex);
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  program.StorePosition(program.CreateConstruct(SLType::Float4, {zero, zero, zero, one}));

  SPIRVVertexShaderBuilder vertexBuilder;
  std::string error = {};
  bool ok = false;
  const auto vertexWords =
      BuildStage(&vertexBuilder, program.IR(), ShaderStage::Vertex, &error, &ok);
  ASSERT_TRUE(ok) << error;

  ProgramIRBuilder fragmentProgram = {};
  const auto colorZero = fragmentProgram.CreateConstant(0.0f);
  const auto colorOne = fragmentProgram.CreateConstant(1.0f);
  fragmentProgram.StoreColorOutput(
      fragmentProgram.CreateConstruct(SLType::Float4, {colorZero, colorZero, colorZero, colorOne}));

  SPIRVFragmentShaderBuilder fragmentBuilder;
  const auto fragmentWords =
      BuildStage(&fragmentBuilder, fragmentProgram.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  ShaderModuleDescriptor vertexDesc = {};
  vertexDesc.format = ShaderCodeFormat::SPIRV;
  vertexDesc.stage = ShaderStage::Vertex;
  vertexDesc.binaryData = WordsToBytes(vertexWords);
  auto vertexModule = gpu->createShaderModule(vertexDesc);
  ASSERT_TRUE(vertexModule != nullptr);

  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::SPIRV;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.binaryData = WordsToBytes(fragmentWords);
  auto fragmentModule = gpu->createShaderModule(fragmentDesc);
  ASSERT_TRUE(fragmentModule != nullptr);

  RenderPipelineDescriptor pipelineDesc = {};
  pipelineDesc.vertex.module = vertexModule;
  pipelineDesc.fragment.module = fragmentModule;
  pipelineDesc.fragment.colorAttachments.push_back({});
  auto pipeline = gpu->createRenderPipeline(pipelineDesc);
  ASSERT_TRUE(pipeline != nullptr) << "the generated SPIR-V modules did not form a pipeline";
}

TEST(SPIRVShaderBuilderTest, VulkanAcceptsUniformAndSamplerPipeline) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  if (context->backend() != Backend::Vulkan) {
    GTEST_SKIP() << "the Vulkan backend is not active";
  }
  auto* gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  std::string error = {};
  ProgramIRBuilder vertexProgram = {};
  vertexProgram.SetStage(ShaderStage::Vertex);
  const auto zero = vertexProgram.CreateConstant(0.0f);
  const auto one = vertexProgram.CreateConstant(1.0f);
  vertexProgram.StorePosition(
      vertexProgram.CreateConstruct(SLType::Float4, {zero, zero, zero, one}));
  // Every draw program carries the vertex block, so the fragment block is the second logical
  // binding. Declaring it here keeps the layout ordered the way the draw side writes it.
  vertexProgram.AddUniform({"RTAdjust", SLType::Float4, Precision::High, ShaderStage::Vertex, 1});

  ProgramIRBuilder fragmentProgram = {};
  const auto tint = fragmentProgram.AddUniform(
      {"Tint", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  const auto sampler =
      fragmentProgram.AddSampler({"TextureSampler_0", SLType::Texture2DSampler, 0});
  const auto fragmentZero = fragmentProgram.CreateConstant(0.0f);
  const auto coord = fragmentProgram.CreateConstruct(SLType::Float2, {fragmentZero, fragmentZero});
  const auto sample = fragmentProgram.CreateTextureSample(sampler, coord, "textureColor");
  fragmentProgram.StoreColorOutput(fragmentProgram.CreateBinary(IRBinaryOp::Mul, sample, tint));

  SPIRVProgramModules modules = {};
  ASSERT_TRUE(
      SPIRVProgramBuilder::Build(vertexProgram.IR(), fragmentProgram.IR(), &modules, &error))
      << error;

  ShaderModuleDescriptor vertexDesc = {};
  vertexDesc.format = ShaderCodeFormat::SPIRV;
  vertexDesc.stage = ShaderStage::Vertex;
  vertexDesc.binaryData = WordsToBytes(modules.vertex);
  vertexDesc.uniformSlots = {{VertexUniformBlockName, VERTEX_UBO_BINDING_POINT}};
  auto vertexModule = gpu->createShaderModule(vertexDesc);
  ASSERT_TRUE(vertexModule != nullptr);

  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::SPIRV;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.binaryData = WordsToBytes(modules.fragment);
  fragmentDesc.uniformSlots = {{FragmentUniformBlockName, FRAGMENT_UBO_BINDING_POINT}};
  auto fragmentModule = gpu->createShaderModule(fragmentDesc);
  ASSERT_TRUE(fragmentModule != nullptr);

  BindingLayout bindingLayout = {};
  ASSERT_TRUE(modules.layout.BuildBindingLayout(&bindingLayout, &error)) << error;

  RenderPipelineDescriptor pipelineDesc = {};
  pipelineDesc.vertex.module = vertexModule;
  pipelineDesc.fragment.module = fragmentModule;
  pipelineDesc.fragment.colorAttachments.push_back({});
  pipelineDesc.layout = bindingLayout;
  auto pipeline = gpu->createRenderPipeline(pipelineDesc);
  ASSERT_TRUE(pipeline != nullptr) << "the generated layout did not match the SPIR-V";
}

TEST(SPIRVShaderBuilderTest, VulkanMapsALogicalTextureBindingToItsPhysicalUnit) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  if (context->backend() != Backend::Vulkan) {
    GTEST_SKIP() << "the Vulkan backend is not active";
  }
  auto* gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  std::string error = {};
  auto pipeline = MakeSamplerPipeline(gpu, 7, &error);
  ASSERT_TRUE(pipeline != nullptr) << error;
  TextureDescriptor textureDescriptor(1, 1, PixelFormat::RGBA_8888);
  auto texture = gpu->createTexture(textureDescriptor);
  ASSERT_TRUE(texture != nullptr);
  const uint8_t green[4] = {0, 255, 0, 255};
  gpu->queue()->writeTexture(texture, Rect::MakeWH(1, 1), green, sizeof(green));
  auto sampler = gpu->createSampler(SamplerDescriptor(AddressMode::ClampToEdge,
                                                      AddressMode::ClampToEdge, FilterMode::Nearest,
                                                      FilterMode::Nearest, MipmapMode::None));
  ASSERT_TRUE(sampler != nullptr);

  uint32_t centerPixel = 0;
  ASSERT_TRUE(DrawSamplerPipeline(gpu, context, pipeline, texture, sampler, 7,
                                  PMColor::Transparent(), &centerPixel));
  EXPECT_EQ(centerPixel, 0xFF00FF00u)
      << "logical binding 7 must resolve to the first declared physical descriptor unit";
}

TEST(SPIRVShaderBuilderTest, VulkanCompletesAnUnboundSamplerWithThePlaceholder) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  if (context->backend() != Backend::Vulkan) {
    GTEST_SKIP() << "the Vulkan backend is not active";
  }
  auto* gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  std::string error = {};
  auto pipeline = MakeSamplerPipeline(gpu, 0, &error);
  ASSERT_TRUE(pipeline != nullptr) << error;

  uint32_t centerPixel = 0;
  ASSERT_TRUE(DrawSamplerPipeline(gpu, context, pipeline, nullptr, nullptr, 0, PMColor::Red(),
                                  &centerPixel));
  EXPECT_EQ(centerPixel, 0u)
      << "the draw must survive an unbound declared sampler and read the transparent placeholder";
}

TEST(SPIRVShaderBuilderTest, VulkanDrawsGeneratedTriangle) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  if (context->backend() != Backend::Vulkan) {
    GTEST_SKIP() << "the Vulkan backend is not active";
  }
  auto* gpu = context->gpu();
  ASSERT_TRUE(gpu != nullptr);

  std::string error = {};
  auto vertexModule = MakeAttributeVertexModule(gpu, &error);
  ASSERT_TRUE(vertexModule != nullptr) << error;

  ProgramIRBuilder fragmentProgram = {};
  const auto varying =
      fragmentProgram.AddVarying({"vColor", SLType::Float4, Precision::High, 0, false});
  fragmentProgram.StoreColorOutput(varying);

  SPIRVFragmentShaderBuilder fragmentBuilder;
  bool ok = false;
  const auto fragmentWords =
      BuildStage(&fragmentBuilder, fragmentProgram.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::SPIRV;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.binaryData = WordsToBytes(fragmentWords);
  auto fragmentModule = gpu->createShaderModule(fragmentDesc);
  ASSERT_TRUE(fragmentModule != nullptr);

  RenderPipelineDescriptor pipelineDesc = {};
  Attribute positionAttribute = {"aPosition", VertexFormat::Float2};
  pipelineDesc.vertex.bufferLayouts = {VertexBufferLayout({positionAttribute})};
  pipelineDesc.vertex.module = vertexModule;
  pipelineDesc.fragment.module = fragmentModule;
  pipelineDesc.fragment.colorAttachments.push_back({});
  auto pipeline = gpu->createRenderPipeline(pipelineDesc);
  ASSERT_TRUE(pipeline != nullptr);

  struct Vertex {
    float x;
    float y;
  };
  const Vertex vertices[] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, 1.0f}};
  auto vertexBuffer = gpu->createBuffer(sizeof(vertices), GPUBufferUsage::VERTEX);
  ASSERT_TRUE(vertexBuffer != nullptr);
  auto* mapped = static_cast<Vertex*>(vertexBuffer->map());
  ASSERT_TRUE(mapped != nullptr);
  std::memcpy(mapped, vertices, sizeof(vertices));
  vertexBuffer->unmap();

  constexpr int SIZE = 64;
  TextureDescriptor renderTextureDesc(
      SIZE, SIZE, PixelFormat::RGBA_8888, false, 1,
      TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto renderTexture = gpu->createTexture(renderTextureDesc);
  ASSERT_TRUE(renderTexture != nullptr);

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);
  RenderPassDescriptor renderPassDesc(renderTexture, LoadAction::Clear, StoreAction::Store,
                                      PMColor::Transparent());
  auto renderPass = encoder->beginRenderPass(renderPassDesc);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setPipeline(std::move(pipeline));
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->draw(PrimitiveType::TriangleStrip, 4, 1);
  renderPass->end();

  auto commandBuffer = encoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  auto surface =
      Surface::MakeFrom(context, renderTexture->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_TRUE(surface != nullptr);
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  uint32_t centerPixel = 0;
  ASSERT_TRUE(surface->readPixels(info, &centerPixel, SIZE / 2, SIZE / 2));
  EXPECT_EQ(centerPixel, 0xFF0000FFu) << "the generated shaders did not pass the varying";
}
#endif

// GLSL's vec4(x) fills every component with x. SPIR-V's OpCompositeConstruct takes one operand per
// component, so a single operand has to be repeated or the module is invalid.
TEST(SPIRVShaderBuilderTest, BroadcastsASingleScalarInAConstruct) {
  ProgramIRBuilder program = {};
  const auto one = program.CreateConstant(1.0f);
  const auto splat = program.CreateConstruct(SLType::Float4, {one});
  ASSERT_NE(splat, INVALID_VALUE_ID);
  program.StoreColorOutput(splat);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  std::vector<uint32_t> operands = {};
  ASSERT_TRUE(FindInstructionOperands(words, spirv::OP_COMPOSITE_CONSTRUCT, &operands));
  EXPECT_EQ(operands.size(), 4u);
}

// A two-operand test emits the comparison its op names, so the module keeps the ordered float
// comparison a less-equal test needs and the equality one an equal test needs.
TEST(SPIRVShaderBuilderTest, EmitsTheTwoOperandBreakTests) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto sum = program.CreateSlot(SLType::Float4, "sum");
  program.AssignSlot(sum, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(3), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    const auto weight = program.CreateSwizzle(program.ReadSlot(sum), "x");
    program.CreateBreakWhen(IRConditionOp::LessEqual, weight, zero);
    program.CreateBreakWhen(IRConditionOp::Equal, weight, zero);
  }
  program.StoreColorOutput(program.ReadSlot(sum));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_ORD_LESS_THAN_EQUAL));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_ORD_EQUAL));
  EXPECT_TRUE(ConditionalsAreStructured(words));
}

// A conditional break emits a conditional branch, so it needs a selection merge like any other
// conditional; the true arm is the break that leaves the loop, the false arm continues after it.
TEST(SPIRVShaderBuilderTest, StructuresAConditionalBreakInsideABranch) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  const auto sum = program.CreateSlot(SLType::Float4, "sum");
  program.AssignSlot(sum, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(3), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    const auto weight = program.CreateSwizzle(program.ReadSlot(sum), "x");
    {
      ProgramIRBuilder::IfScope branch(&program, IRConditionOp::LessEqual, weight, one);
      ASSERT_TRUE(branch.opened());
      program.CreateBreakWhen(IRConditionOp::Equal, weight, zero);
    }
  }
  program.StoreColorOutput(program.ReadSlot(sum));
  ASSERT_FALSE(program.Failed()) << program.Failure();

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;

  EXPECT_TRUE(ConditionalsAreStructured(words))
      << "a break inside a branch must still emit a selection merge before its conditional branch";
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_SELECTION_MERGE));
}
TEST(SPIRVShaderBuilderTest, EmitsTheMathFormsAsExtendedInstructions) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto one = program.CreateConstant(1.0f);
  const auto two = program.CreateConstant(2.0f);
  const auto matrix =
      program.AddUniform({"matrix", SLType::Float4x4, Precision::High, ShaderStage::Fragment, 1});
  const auto floored = program.CreateMath(IRMathOp::Floor, {one});
  const auto rooted = program.CreateMath(IRMathOp::Sqrt, {two});
  const auto cosined = program.CreateMath(IRMathOp::Cos, {one});
  const auto sined = program.CreateMath(IRMathOp::Sin, {two});
  const auto arc = program.CreateMath(IRMathOp::Atan2, {one, two});
  const auto negated = program.CreateMath(IRMathOp::Negate, {one});
  const auto narrowed = program.CreateMath(IRMathOp::Mat3FromMat4, {matrix});
  for (const auto value : {floored, rooted, cosined, sined, arc, negated, narrowed}) {
    ASSERT_NE(value, INVALID_VALUE_ID);
  }
  const auto vector = program.CreateConstruct(SLType::Float3, {one, one, one});
  ASSERT_NE(vector, INVALID_VALUE_ID);
  const auto product = program.CreateBinary(IRBinaryOp::Mul, narrowed, vector);
  ASSERT_NE(product, INVALID_VALUE_ID);
  const auto x = program.CreateSwizzle(product, "x");
  ASSERT_NE(x, INVALID_VALUE_ID);
  // Every math node has to reach the output, or the builder leaves it out as a dead node.
  const auto first = program.CreateBinary(IRBinaryOp::Add, floored, rooted);
  const auto second = program.CreateBinary(IRBinaryOp::Add, cosined, sined);
  const auto third = program.CreateBinary(IRBinaryOp::Add, arc, negated);
  ASSERT_NE(first, INVALID_VALUE_ID);
  ASSERT_NE(second, INVALID_VALUE_ID);
  ASSERT_NE(third, INVALID_VALUE_ID);
  program.StoreColorOutput(program.CreateConstruct(SLType::Float4, {first, second, third, x}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  const auto scan = ScanInstructions(words);
  // The GLSL.std.450 set is imported once, and every form that has an instruction uses it.
  EXPECT_EQ(scan.imports, 1);
  EXPECT_EQ(scan.extInst, 5);
  // Floor 8, Sin 13, Cos 14, Atan2 25, Sqrt 31.
  for (const uint32_t instruction : {8u, 13u, 14u, 25u, 31u}) {
    EXPECT_NE(std::find(scan.extInstructions.begin(), scan.extInstructions.end(), instruction),
              scan.extInstructions.end())
        << "instruction " << instruction;
  }
  // The negation has no extended form, and the narrowing reads three columns and builds a matrix.
  // The rest of the program may read and build composites of its own, so these are lower bounds.
  EXPECT_EQ(scan.negate, 1);
  EXPECT_GE(scan.compositeExtract, 3);
  EXPECT_GE(scan.vectorShuffle, 3);
  EXPECT_GE(scan.compositeConstruct, 1);
}

TEST(SPIRVShaderBuilderTest, EmitsTheIntegerOperations) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto three = program.CreateIntConstant(3);
  const auto two = program.CreateIntConstant(2);
  std::vector<ValueID> floats = {};
  for (const auto op : {IRBinaryOp::Rem, IRBinaryOp::BitAnd, IRBinaryOp::BitOr, IRBinaryOp::BitXor,
                        IRBinaryOp::ShiftLeft, IRBinaryOp::ShiftRight}) {
    const auto value = program.CreateBinary(op, three, two);
    ASSERT_NE(value, INVALID_VALUE_ID);
    const auto asFloat = program.CreateConvert(value, SLType::Float);
    ASSERT_NE(asFloat, INVALID_VALUE_ID);
    floats.push_back(asFloat);
  }
  const auto first = program.CreateBinary(IRBinaryOp::Add, floats[0], floats[1]);
  const auto second = program.CreateBinary(IRBinaryOp::Add, floats[2], floats[3]);
  ASSERT_NE(first, INVALID_VALUE_ID);
  ASSERT_NE(second, INVALID_VALUE_ID);
  program.StoreColorOutput(
      program.CreateConstruct(SLType::Float4, {first, second, floats[4], floats[5]}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  EXPECT_GE(CountOpcode(words, spirv::OP_S_REM), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_BITWISE_AND), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_BITWISE_OR), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_BITWISE_XOR), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_SHIFT_LEFT_LOGICAL), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_SHIFT_RIGHT_ARITHMETIC), 1);
}

TEST(SPIRVShaderBuilderTest, EmitsAMatrixColumnAsACompositeExtract) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto one = program.CreateConstant(1.0f);
  std::vector<ValueID> columns = {};
  for (size_t column = 0; column < 4; ++column) {
    columns.push_back(program.CreateConstruct(SLType::Float4, {one, one, one, one}));
  }
  const auto matrix = program.CreateConstruct(SLType::Float4x4, columns);
  ASSERT_NE(matrix, INVALID_VALUE_ID);
  const auto second = program.MatrixColumn(matrix, program.CreateIntConstant(2));
  ASSERT_NE(second, INVALID_VALUE_ID);
  program.StoreColorOutput(second);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  EXPECT_GE(CountOpcode(words, spirv::OP_COMPOSITE_EXTRACT), 1);
}

TEST(SPIRVShaderBuilderTest, EmitsBoolConstantsComparisonsAndConnectives) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto one = program.CreateConstant(1.0f);
  const auto yes = program.CreateBoolConstant(true);
  const auto less = program.CreateCompare(IRCompareOp::Less, one, one);
  const auto both = program.CreateLogical(IRLogicalOp::And, {less, yes});
  const auto negated = program.CreateLogical(IRLogicalOp::Not, {less});
  const auto first = program.CreateConvert(both, SLType::Float);
  const auto second = program.CreateConvert(negated, SLType::Float);
  ASSERT_NE(first, INVALID_VALUE_ID);
  ASSERT_NE(second, INVALID_VALUE_ID);
  program.StoreColorOutput(program.CreateConstruct(SLType::Float4, {first, second, one, one}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  EXPECT_GE(CountOpcode(words, spirv::OP_TYPE_BOOL), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_CONSTANT_TRUE), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_F_ORD_LESS_THAN), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_LOGICAL_AND), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_LOGICAL_NOT), 1);
  // A bool reads as a number through a select.
  EXPECT_GE(CountOpcode(words, spirv::OP_SELECT), 1);
}

TEST(SPIRVShaderBuilderTest, EmitsTheDerivativesAndTheTranscendentalForms) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto one = program.CreateConstant(1.0f);
  const auto dx = program.CreateDerivative(IRDerivativeOp::Dx, one);
  const auto dy = program.CreateDerivative(IRDerivativeOp::Dy, one);
  const auto width = program.CreateDerivative(IRDerivativeOp::Fwidth, one);
  const auto exp = program.CreateMath(IRMathOp::Exp, {one});
  const auto log = program.CreateMath(IRMathOp::Log, {one});
  const auto rsqrt = program.CreateMath(IRMathOp::InverseSqrt, {one});
  const auto tan = program.CreateMath(IRMathOp::Tan, {one});
  const auto asin = program.CreateMath(IRMathOp::Asin, {one});
  const auto acos = program.CreateMath(IRMathOp::Acos, {one});
  const auto atan = program.CreateMath(IRMathOp::Atan, {one});
  const auto exp2 = program.CreateMath(IRMathOp::Exp2, {one});
  const auto log2 = program.CreateMath(IRMathOp::Log2, {one});
  for (const auto value : {dx, dy, width, exp, log, rsqrt, tan, asin, acos, atan, exp2, log2}) {
    ASSERT_NE(value, INVALID_VALUE_ID);
  }
  const auto first = program.CreateBinary(IRBinaryOp::Add, dx, dy);
  const auto second = program.CreateBinary(IRBinaryOp::Add, width, exp);
  const auto third = program.CreateBinary(IRBinaryOp::Add, log, rsqrt);
  const auto fourth = program.CreateBinary(IRBinaryOp::Add, tan, asin);
  const auto fifth = program.CreateBinary(IRBinaryOp::Add, acos, atan);
  const auto sixth = program.CreateBinary(IRBinaryOp::Add, exp2, log2);
  const auto seventh = program.CreateBinary(IRBinaryOp::Add, fourth, fifth);
  program.StoreColorOutput(program.CreateConstruct(
      SLType::Float4,
      {first, second, program.CreateBinary(IRBinaryOp::Add, third, sixth), seventh}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  EXPECT_GE(CountOpcode(words, spirv::OP_DP_DX), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_DP_DY), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_FWIDTH), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_EXT_INST), 9);
}

TEST(SPIRVShaderBuilderTest, EmitsExplicitLevelAndTexelReads) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto sampler = program.AddSampler({"sTexture", SLType::Texture2DSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  const auto one = program.CreateConstant(1.0f);
  const auto coordinate = program.CreateConstruct(SLType::Float2, {one, one});
  const auto lod = program.CreateConstant(2.0f);
  const auto lifted = program.CreateTextureSampleLod(sampler, coordinate, lod);
  const auto intCoordinate = program.CreateConstruct(
      SLType::Int2, {program.CreateIntConstant(0), program.CreateIntConstant(1)});
  const auto level = program.CreateIntConstant(0);
  const auto texel = program.CreateTextureFetch(sampler, intCoordinate, level);
  ASSERT_NE(lifted, INVALID_VALUE_ID) << program.Failure();
  ASSERT_NE(texel, INVALID_VALUE_ID) << program.Failure();
  program.StoreColorOutput(program.CreateBinary(IRBinaryOp::Add, lifted, texel));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  EXPECT_GE(CountOpcode(words, spirv::OP_IMAGE_SAMPLE_EXPLICIT_LOD), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_IMAGE_FETCH), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_IMAGE), 1);
}

TEST(SPIRVShaderBuilderTest, EmitsTheUnsignedOperations) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto three = program.CreateUintConstant(3u);
  const auto two = program.CreateUintConstant(2u);
  const auto quotient = program.CreateBinary(IRBinaryOp::Div, three, two);
  const auto remainder = program.CreateBinary(IRBinaryOp::Rem, three, two);
  const auto shifted = program.CreateBinary(IRBinaryOp::ShiftRight, three, two);
  const auto smaller = program.CreateCompare(IRCompareOp::Less, three, two);
  const auto smallest = program.CreateBinary(IRBinaryOp::Min, three, two);
  const auto asFloat = program.CreateConvert(three, SLType::Float);
  const auto asInt = program.CreateConvert(three, SLType::Int);
  const auto asBool = program.CreateConvert(smaller, SLType::Float);
  for (const auto value : {quotient, remainder, shifted, smallest, asFloat, asInt, asBool}) {
    ASSERT_NE(value, INVALID_VALUE_ID) << program.Failure();
  }
  const auto first = program.CreateBinary(IRBinaryOp::Add, asFloat, asBool);
  const auto second = program.CreateConvert(asInt, SLType::Float);
  ASSERT_NE(second, INVALID_VALUE_ID) << program.Failure();
  program.StoreColorOutput(
      program.CreateConstruct(SLType::Float4, {first, second, asFloat, asFloat}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  EXPECT_GE(CountOpcode(words, spirv::OP_U_DIV), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_U_MOD), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_SHIFT_RIGHT_LOGICAL), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_U_LESS_THAN), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_CONVERT_U_TO_F), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_BITCAST), 1);
}

TEST(SPIRVShaderBuilderTest, EmitsAGradientTextureRead) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto sampler = program.AddSampler({"sTexture", SLType::Texture2DSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  const auto one = program.CreateConstant(1.0f);
  const auto pair = program.CreateConstruct(SLType::Float2, {one, one});
  const auto read = program.CreateTextureSampleGrad(sampler, pair, pair, pair);
  ASSERT_NE(read, INVALID_VALUE_ID) << program.Failure();
  program.StoreColorOutput(read);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  EXPECT_GE(CountOpcode(words, spirv::OP_IMAGE_SAMPLE_EXPLICIT_LOD), 1);
}

TEST(SPIRVShaderBuilderTest, EmitsATextureSizeQuery) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto sampler = program.AddSampler({"sTexture", SLType::Texture2DSampler, 0});
  ASSERT_NE(sampler, INVALID_VALUE_ID);
  const auto size = program.CreateTextureSize(sampler, program.CreateIntConstant(0));
  ASSERT_NE(size, INVALID_VALUE_ID) << program.Failure();
  const auto asFloat = program.CreateConvert(size, SLType::Float2);
  ASSERT_NE(asFloat, INVALID_VALUE_ID) << program.Failure();
  program.StoreColorOutput(program.CreateConstruct(SLType::Float4, {asFloat, asFloat}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  EXPECT_GE(CountOpcode(words, spirv::OP_IMAGE_QUERY_SIZE_LOD), 1);
}

TEST(SPIRVShaderBuilderTest, EmitsPowMixAndTheSmoothStepPolynomial) {
  ProgramIRBuilder program = {};
  program.SetStage(ShaderStage::Fragment);
  const auto one = program.CreateConstant(1.0f);
  const auto pair = program.CreateConstruct(SLType::Float2, {one, one});
  const auto power = program.CreateMath(IRMathOp::Pow, {pair, one});
  const auto ramp = program.CreateMath(IRMathOp::SmoothStep, {one, pair, pair});
  const auto blend = program.CreateMath(IRMathOp::Mix, {power, ramp, one});
  ASSERT_NE(blend, INVALID_VALUE_ID) << program.Failure();
  program.StoreColorOutput(program.CreateConstruct(SLType::Float4, {blend, blend}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  bool ok = false;
  const auto words = BuildStage(&builder, program.IR(), ShaderStage::Fragment, &error, &ok);
  ASSERT_TRUE(ok) << error;
  // pow and mix are two extended instructions; smoothstep is a clamp and four arithmetic ops.
  EXPECT_GE(CountOpcode(words, spirv::OP_EXT_INST), 3);
  EXPECT_GE(CountOpcode(words, spirv::OP_F_DIV), 1);
  EXPECT_GE(CountOpcode(words, spirv::OP_F_MUL), 3);
}

}  // namespace tgfx
