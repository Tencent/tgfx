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

#include <cstdlib>
#include <fstream>
#include "gpu/ShaderBindingContract.h"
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
// operand for the opcodes these tests inspect (OpLoad, OpVariable and OpAccessChain).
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

bool EmitFragmentStatements(SPIRVShaderBuilder* builder, const ProgramIR& program,
                            std::string* error) {
  for (const auto& statement : program.fragmentStatements) {
    switch (statement.kind) {
      case IRStatementKind::Assign:
        if (!builder->Assign(program, statement.dst, statement.src, error)) {
          return false;
        }
        break;
      case IRStatementKind::StoreOutput:
        if (!builder->StoreOutput(program, statement.dst.base, statement.src, error)) {
          return false;
        }
        break;
      case IRStatementKind::Discard:
        if (!builder->EmitDiscard(program, statement.src, error)) {
          return false;
        }
        break;
      case IRStatementKind::DiscardWhen:
        if (!builder->EmitDiscardWhen(program, statement, error)) {
          return false;
        }
        break;
      case IRStatementKind::BreakWhen:
        if (!builder->EmitBreakWhen(program, statement, error)) {
          return false;
        }
        break;
      case IRStatementKind::ForLoopBegin:
        if (!builder->BeginForLoop(program, statement, error)) {
          return false;
        }
        break;
      case IRStatementKind::ForLoopEnd:
        if (!builder->EndForLoop(error)) {
          return false;
        }
        break;
      case IRStatementKind::IfBegin:
        if (!builder->BeginIf(program, statement, error)) {
          return false;
        }
        break;
      case IRStatementKind::IfEnd:
        if (!builder->EndIf(error)) {
          return false;
        }
        break;
      case IRStatementKind::StoreVarying:
        return false;
    }
  }
  return true;
}

}  // namespace

TEST(SPIRVShaderBuilderTest, EmitsConstantsConstructAndStore) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto color = program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.StoreOutput(output, color);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  ASSERT_TRUE(builder.EmitValue(program.IR(), color, &valueId, &error)) << error;
  EXPECT_NE(valueId, 0u);
  ASSERT_TRUE(builder.StoreOutput(program.IR(), color, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;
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
  const auto output = program.CreateConstruct(SLType::Float4, {doubled, zero});

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  ASSERT_TRUE(builder.EmitValue(program.IR(), output, &valueId, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_VECTOR_SHUFFLE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_MUL));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_COMPOSITE_CONSTRUCT));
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
    const auto output = program.CreateConstruct(SLType::Float4, {picked, zero, zero, zero});

    SPIRVShaderBuilder builder(ShaderStage::Fragment);
    std::string error = {};
    ASSERT_TRUE(builder.Begin(&error)) << error;
    uint32_t valueId = 0;
    ASSERT_TRUE(builder.EmitValue(program.IR(), output, &valueId, &error)) << error;
    const auto words = builder.Finish(&error);
    ASSERT_FALSE(words.empty()) << error;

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
  const auto output = program.CreateConstruct(SLType::Float4, {xy, zero, zero});

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  ASSERT_TRUE(builder.EmitValue(program.IR(), output, &valueId, &error)) << error;
  ASSERT_TRUE(builder.StoreOutput(program.IR(), output, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;
  WriteIfRequested(words);

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_VARIABLE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOAD));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_VECTOR_SHUFFLE));
}

TEST(SPIRVShaderBuilderTest, EmitsLocalLoadAndAssign) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto color = program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  const auto local =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "color");
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.StoreOutput(output, local);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  ASSERT_TRUE(builder.Assign(program.IR(), {local}, color, &error)) << error;
  ASSERT_TRUE(builder.StoreOutput(program.IR(), local, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;
  WriteIfRequested(words);

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_VARIABLE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_STORE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOAD));
}

TEST(SPIRVShaderBuilderTest, EmitsTextureSample) {
  ProgramIRBuilder program = {};
  const auto sampler = program.AddSampler({"TextureSampler_0", SLType::Texture2DSampler, 0});
  const auto zero = program.CreateConstant(0.0f);
  const auto coord = program.CreateConstruct(SLType::Float2, {zero, zero});
  const auto sample = program.CreateTextureSample(sampler, coord, "textureColor");

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  const auto& statements = program.IR().StatementsOf(ShaderStage::Fragment);
  ASSERT_FALSE(statements.empty());
  ASSERT_TRUE(builder.Assign(program.IR(), statements.back().dst, statements.back().src, &error))
      << error;
  ASSERT_TRUE(builder.StoreOutput(program.IR(), sample, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;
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

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  const auto& statements = program.IR().StatementsOf(ShaderStage::Fragment);
  ASSERT_FALSE(statements.empty());
  EXPECT_FALSE(builder.Assign(program.IR(), statements.back().dst, statements.back().src, &error));
  EXPECT_NE(error.find("sampler2DRect"), std::string::npos);
}

TEST(SPIRVShaderBuilderTest, EmitsUniformBlockLoad) {
  ProgramIRBuilder program = {};
  const auto uniform =
      program.AddUniform({"Color", SLType::Float4, Precision::High, ShaderStage::Fragment, 1});
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.StoreOutput(output, uniform);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  ASSERT_TRUE(builder.EmitValue(program.IR(), uniform, &valueId, &error)) << error;
  ASSERT_TRUE(builder.StoreOutput(program.IR(), uniform, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;
  WriteIfRequested(words);

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_TYPE_STRUCT));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_MEMBER_DECORATE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_ACCESS_CHAIN));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOAD));
}

TEST(SPIRVShaderBuilderTest, RejectsAWholeArrayUniformRead) {
  ProgramIRBuilder program = {};
  const auto kernel =
      program.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 17});

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  EXPECT_FALSE(builder.EmitValue(program.IR(), kernel, &valueId, &error));
  EXPECT_NE(error.find("through an index"), std::string::npos);
}

TEST(SPIRVShaderBuilderTest, EmitsAnIndexAccessChain) {
  ProgramIRBuilder program = {};
  const auto kernel =
      program.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  const auto element = program.Index(kernel, program.CreateIntConstant(2));
  ASSERT_NE(element, INVALID_VALUE_ID);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  ASSERT_TRUE(builder.EmitValue(program.IR(), element, &valueId, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;
  WriteIfRequested(words);

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_TYPE_ARRAY));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_ACCESS_CHAIN));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOAD));
}

TEST(SPIRVShaderBuilderTest, LoadsADynamicArrayIndexBeforeTheAccessChain) {
  ProgramIRBuilder program = {};
  const auto kernel =
      program.AddUniform({"Kernel", SLType::Float4, Precision::High, ShaderStage::Fragment, 4});
  const auto zero = program.CreateConstant(0.0f);
  const auto sum = program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  program.Assign({sum}, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(3), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    const auto element = program.Index(kernel, loop.counter());
    ASSERT_NE(element, INVALID_VALUE_ID);
    program.Assign({sum}, element);
  }
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.MarkStageRole(output, IRStageRole::FragmentOutput);
  program.StoreOutput(output, sum);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  ASSERT_TRUE(EmitFragmentStatements(&builder, program.IR(), &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;

  std::vector<uint32_t> operands = {};
  ASSERT_TRUE(FindInstructionOperands(words, spirv::OP_ACCESS_CHAIN, &operands));
  ASSERT_FALSE(operands.empty());
  EXPECT_TRUE(IsResultOfOpcode(words, operands.back(), spirv::OP_LOAD))
      << "the loop counter must be loaded to an integer value before OpAccessChain";
}

TEST(SPIRVShaderBuilderTest, ReloadsASamplerAfterItsLoop) {
  ProgramIRBuilder program = {};
  const auto sampler = program.AddSampler({"TextureSampler_0", SLType::Texture2DSampler, 0});
  const auto zero = program.CreateConstant(0.0f);
  const auto coord = program.CreateConstruct(SLType::Float2, {zero, zero});
  const auto sum = program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  program.Assign({sum}, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(1), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    const auto sample = program.CreateTextureSample(sampler, coord, "loopSample");
    ASSERT_NE(sample, INVALID_VALUE_ID);
    program.Assign({sum}, sample);
  }
  const auto after = program.CreateTextureSample(sampler, coord, "afterSample");
  ASSERT_NE(after, INVALID_VALUE_ID);
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.MarkStageRole(output, IRStageRole::FragmentOutput);
  program.StoreOutput(output, after);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  ASSERT_TRUE(EmitFragmentStatements(&builder, program.IR(), &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;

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
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.MarkStageRole(output, IRStageRole::FragmentOutput);
  program.StoreOutput(output, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  ASSERT_TRUE(EmitFragmentStatements(&builder, program.IR(), &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_ORD_GREATER_THAN));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_SELECTION_MERGE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_BRANCH_CONDITIONAL));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_KILL));
}

// A branch is a structured selection: the not-equal test, the merge the body continues into and
// the merge block itself, with the body's store between the conditional branch and the merge.
TEST(SPIRVShaderBuilderTest, EmitsABranch) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  const auto err = program.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "err");
  program.Assign({err}, one);
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.Assign({output}, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::IfScope branch(&program, IRConditionOp::NotEqual, err, zero);
    ASSERT_TRUE(branch.opened());
    program.Assign({output}, program.CreateConstruct(SLType::Float4, {one, one, one, one}));
  }
  program.MarkStageRole(output, IRStageRole::FragmentOutput);
  program.StoreOutput(output, output);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  ASSERT_TRUE(EmitFragmentStatements(&builder, program.IR(), &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_UNORD_NOT_EQUAL));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_SELECTION_MERGE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_BRANCH_CONDITIONAL));
}

// An integer test compares with the integer opcode.
TEST(SPIRVShaderBuilderTest, ComparesIntegerBranchTestsWithTheIntegerOpcode) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateIntConstant(0);
  const auto one = program.CreateIntConstant(1);
  const auto count = program.CreateValue(SLType::Int, Precision::High, IRValueKind::Local, "count");
  program.Assign({count}, one);
  const auto zero4 = program.CreateConstruct(
      SLType::Float4, {program.CreateConstant(0.0f), program.CreateConstant(0.0f),
                       program.CreateConstant(0.0f), program.CreateConstant(0.0f)});
  {
    ProgramIRBuilder::IfScope branch(&program, IRConditionOp::NotEqual, count, zero);
    ASSERT_TRUE(branch.opened());
    program.CreateDiscardWhen(program.CreateConstant(1.0f));
  }
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.MarkStageRole(output, IRStageRole::FragmentOutput);
  program.StoreOutput(output, zero4);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  ASSERT_TRUE(EmitFragmentStatements(&builder, program.IR(), &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_I_NOT_EQUAL));
  EXPECT_FALSE(ContainsOpcode(words, spirv::OP_F_UNORD_NOT_EQUAL));
}

TEST(SPIRVShaderBuilderTest, EmitsAConditionalBreak) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto sum = program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  program.Assign({sum}, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(3), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    program.CreateBreakWhen(zero);
  }
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.MarkStageRole(output, IRStageRole::FragmentOutput);
  program.StoreOutput(output, sum);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  ASSERT_TRUE(EmitFragmentStatements(&builder, program.IR(), &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_LOOP_MERGE));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_ORD_GREATER_THAN));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_BRANCH_CONDITIONAL));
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
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  const auto position = program.CreateConstruct(SLType::Float4, {zero, zero, zero, one});
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "gl_Position");
  program.StoreOutput(output, position);

  SPIRVVertexShaderBuilder builder;
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  ASSERT_TRUE(builder.EmitValue(program.IR(), position, &valueId, &error)) << error;
  ASSERT_TRUE(builder.StoreOutput(program.IR(), position, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;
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
  const auto flatVarying = program.AddVarying({"vFlat", SLType::Float4, Precision::High, 0, true});
  const auto smoothVarying =
      program.AddVarying({"vSmooth", SLType::Float4, Precision::High, 0, false});
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  const auto color = program.CreateConstruct(SLType::Float4, {one, zero, zero, one});
  const auto position = program.CreateConstruct(SLType::Float4, {zero, zero, zero, one});
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "gl_Position");
  program.StoreOutput(output, position);
  program.StoreVarying({flatVarying}, color);
  program.StoreVarying({smoothVarying}, color);

  SPIRVVertexShaderBuilder builder;
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  ASSERT_TRUE(builder.EmitValue(program.IR(), position, &valueId, &error)) << error;
  ASSERT_TRUE(builder.StoreOutput(program.IR(), position, &error)) << error;
  ASSERT_TRUE(builder.StoreVarying(program.IR(), {flatVarying}, color, &error)) << error;
  ASSERT_TRUE(builder.StoreVarying(program.IR(), {smoothVarying}, color, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;

  EXPECT_EQ(CountDecorations(words, spirv::DECORATION_FLAT), 1);
  EXPECT_EQ(CountDecorations(words, spirv::DECORATION_LOCATION), 2);
}

TEST(SPIRVShaderBuilderTest, RejectsUnsupportedExpressions) {
  ProgramIRBuilder program = {};
  const auto input =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "inputColor");
  const auto result = program.CreateCall(OperatorID::Luma, {input, input, input, input});

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  EXPECT_FALSE(builder.EmitValue(program.IR(), result, &valueId, &error));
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
  const auto varying = program.AddVarying({"vColor", SLType::Float4, Precision::High, 0});
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  const auto clipPosition = program.CreateConstruct(SLType::Float4, {positionAttr, zero, one});
  const auto red = program.CreateConstruct(SLType::Float4, {one, zero, zero, one});
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "gl_Position");
  program.StoreOutput(output, clipPosition);
  program.StoreVarying({varying}, red);

  SPIRVVertexShaderBuilder builder;
  if (!builder.Begin(error)) {
    return nullptr;
  }
  uint32_t value = 0;
  if (!builder.EmitValue(program.IR(), clipPosition, &value, error) ||
      !builder.StoreOutput(program.IR(), clipPosition, error) ||
      !builder.StoreVarying(program.IR(), {varying}, red, error)) {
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
  fragmentProgram.AddVarying({"vColor", SLType::Float4, Precision::High, 0});
  const auto sampler =
      fragmentProgram.AddSampler({"TextureSampler_0", SLType::Texture2DSampler, 0});
  const auto zero = fragmentProgram.CreateConstant(0.0f);
  const auto coord = fragmentProgram.CreateConstruct(SLType::Float2, {zero, zero});
  const auto sample = fragmentProgram.CreateTextureSample(sampler, coord, "textureColor");
  const auto output = fragmentProgram.CreateValue(SLType::Float4, Precision::High,
                                                  IRValueKind::Local, "outputColor");
  fragmentProgram.MarkStageRole(output, IRStageRole::FragmentOutput);
  fragmentProgram.StoreOutput(output, sample);

  SPIRVFragmentShaderBuilder fragmentBuilder;
  if (!fragmentBuilder.Begin(error) ||
      !fragmentBuilder.DeclareLocals(fragmentProgram.IR(), error)) {
    return nullptr;
  }
  if (!EmitFragmentStatements(&fragmentBuilder, fragmentProgram.IR(), error)) {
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
  const auto zero = program.CreateConstant(0.0f);
  const auto one = program.CreateConstant(1.0f);
  const auto position = program.CreateConstruct(SLType::Float4, {zero, zero, zero, one});
  const auto positionOutput =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "gl_Position");
  program.StoreOutput(positionOutput, position);

  SPIRVVertexShaderBuilder vertexBuilder;
  std::string error = {};
  ASSERT_TRUE(vertexBuilder.Begin(&error)) << error;
  uint32_t vertexValue = 0;
  ASSERT_TRUE(vertexBuilder.EmitValue(program.IR(), position, &vertexValue, &error)) << error;
  ASSERT_TRUE(vertexBuilder.StoreOutput(program.IR(), position, &error)) << error;
  const auto vertexWords = vertexBuilder.Finish(&error);
  ASSERT_FALSE(vertexWords.empty()) << error;

  ProgramIRBuilder fragmentProgram = {};
  const auto colorZero = fragmentProgram.CreateConstant(0.0f);
  const auto colorOne = fragmentProgram.CreateConstant(1.0f);
  const auto color =
      fragmentProgram.CreateConstruct(SLType::Float4, {colorZero, colorZero, colorZero, colorOne});
  const auto colorOutput = fragmentProgram.CreateValue(SLType::Float4, Precision::High,
                                                       IRValueKind::Local, "outputColor");
  fragmentProgram.StoreOutput(colorOutput, color);

  SPIRVFragmentShaderBuilder fragmentBuilder;
  ASSERT_TRUE(fragmentBuilder.Begin(&error)) << error;
  uint32_t fragmentValue = 0;
  ASSERT_TRUE(fragmentBuilder.EmitValue(fragmentProgram.IR(), color, &fragmentValue, &error))
      << error;
  ASSERT_TRUE(fragmentBuilder.StoreOutput(fragmentProgram.IR(), color, &error)) << error;
  const auto fragmentWords = fragmentBuilder.Finish(&error);
  ASSERT_FALSE(fragmentWords.empty()) << error;

  auto toBytes = [](const std::vector<uint32_t>& words) {
    std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
    std::memcpy(bytes.data(), words.data(), bytes.size());
    return bytes;
  };
  ShaderModuleDescriptor vertexDesc = {};
  vertexDesc.format = ShaderCodeFormat::SPIRV;
  vertexDesc.stage = ShaderStage::Vertex;
  vertexDesc.binaryData = toBytes(vertexWords);
  auto vertexModule = gpu->createShaderModule(vertexDesc);
  ASSERT_TRUE(vertexModule != nullptr);

  ShaderModuleDescriptor fragmentDesc = {};
  fragmentDesc.format = ShaderCodeFormat::SPIRV;
  fragmentDesc.stage = ShaderStage::Fragment;
  fragmentDesc.binaryData = toBytes(fragmentWords);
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
  const auto position = vertexProgram.CreateConstruct(SLType::Float4, {zero, zero, zero, one});
  const auto positionOutput =
      vertexProgram.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "gl_Position");
  vertexProgram.MarkStageRole(positionOutput, IRStageRole::VertexPosition);
  vertexProgram.StoreOutput(positionOutput, position);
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
  const auto color = fragmentProgram.CreateBinary(IRBinaryOp::Mul, sample, tint);
  const auto output = fragmentProgram.CreateValue(SLType::Float4, Precision::High,
                                                  IRValueKind::Local, "outputColor");
  fragmentProgram.MarkStageRole(output, IRStageRole::FragmentOutput);
  fragmentProgram.StoreOutput(output, color);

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
  const auto varying = fragmentProgram.AddVarying({"vColor", SLType::Float4, Precision::High, 0});
  const auto output = fragmentProgram.CreateValue(SLType::Float4, Precision::High,
                                                  IRValueKind::Local, "outputColor");
  fragmentProgram.StoreOutput(output, varying);

  SPIRVFragmentShaderBuilder fragmentBuilder;
  ASSERT_TRUE(fragmentBuilder.Begin(&error)) << error;
  uint32_t value = 0;
  ASSERT_TRUE(fragmentBuilder.EmitValue(fragmentProgram.IR(), varying, &value, &error)) << error;
  ASSERT_TRUE(fragmentBuilder.StoreOutput(fragmentProgram.IR(), varying, &error)) << error;
  const auto fragmentWords = fragmentBuilder.Finish(&error);
  ASSERT_FALSE(fragmentWords.empty()) << error;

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

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  uint32_t valueId = 0;
  ASSERT_TRUE(builder.EmitValue(program.IR(), splat, &valueId, &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;

  std::vector<uint32_t> operands = {};
  ASSERT_TRUE(FindInstructionOperands(words, spirv::OP_COMPOSITE_CONSTRUCT, &operands));
  EXPECT_EQ(operands.size(), 4u);
}

// A two-operand test emits the comparison its op names, so the module keeps the ordered float
// comparison a less-equal test needs and the equality one an equal test needs.
TEST(SPIRVShaderBuilderTest, EmitsTheTwoOperandBreakTests) {
  ProgramIRBuilder program = {};
  const auto zero = program.CreateConstant(0.0f);
  const auto weight =
      program.CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "weight");
  program.Assign({weight}, zero);
  const auto sum = program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "sum");
  program.Assign({sum}, program.CreateConstruct(SLType::Float4, {zero, zero, zero, zero}));
  {
    ProgramIRBuilder::ForScope loop(&program, program.CreateIntConstant(0),
                                    program.CreateIntConstant(3), program.CreateIntConstant(1),
                                    "index");
    ASSERT_NE(loop.counter(), INVALID_VALUE_ID);
    program.CreateBreakWhen(IRConditionOp::LessEqual, weight, zero);
    program.CreateBreakWhen(IRConditionOp::Equal, weight, zero);
  }
  const auto output =
      program.CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "outputColor");
  program.MarkStageRole(output, IRStageRole::FragmentOutput);
  program.StoreOutput(output, sum);

  SPIRVShaderBuilder builder(ShaderStage::Fragment);
  std::string error = {};
  ASSERT_TRUE(builder.Begin(&error)) << error;
  ASSERT_TRUE(builder.DeclareLocals(program.IR(), &error)) << error;
  ASSERT_TRUE(EmitFragmentStatements(&builder, program.IR(), &error)) << error;
  const auto words = builder.Finish(&error);
  ASSERT_FALSE(words.empty()) << error;

  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_ORD_LESS_THAN_EQUAL));
  EXPECT_TRUE(ContainsOpcode(words, spirv::OP_F_ORD_EQUAL));
}

}  // namespace tgfx
