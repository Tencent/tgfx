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
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
#include "gpu/glsl/GLSLPrinter.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ir/ProgramIRValidation.h"
#include "gpu/printers/ProgramBodyPrinter.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

// A measurement, not a check: it prints how long the text route takes to build, validate and
// print programs of several shapes at growing sizes. A stage whose time grows faster than its node
// count is superlinear and worth a look. It is disabled by default:
//   ./TGFXFullTest_<Backend> --gtest_also_run_disabled_tests \
//       --gtest_filter='ProgramChainBenchmark.*'
using Clock = std::chrono::steady_clock;

double MsSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

struct Shape {
  const char* name = "";
  int steps = 0;     // straight: binary steps; loop: body statements; branch: outputs
  int uniforms = 0;  // fragment uniforms
  int varyings = 0;  // varyings the vertex stage stores and the fragment stage reads
  int history = 0;   // unrelated handles to an existing value
  int depth = 0;     // nested loops, each carrying steps values
};

std::string Indexed(const char* prefix, int index) {
  return std::string(prefix) + std::to_string(index);
}

ValueID Splat(ProgramIRBuilder* ir, float value) {
  const auto scalar = ir->CreateConstant(value);
  return ir->CreateConstruct(SLType::Float4, {scalar, scalar, scalar, scalar});
}

std::vector<ValueID> NestedLoops(ProgramIRBuilder* ir, int depth, std::vector<ValueID> state,
                                 ValueID increment) {
  ProgramIRBuilder::Region loop(ir, ir->CreateIntConstant(0), ir->CreateIntConstant(3),
                                ir->CreateIntConstant(1), "index", state);
  for (size_t i = 0; i < state.size(); ++i) {
    state[i] = ir->CreateBinary(IRBinaryOp::Add, loop.argument(i), increment);
  }
  if (depth > 1) {
    state = NestedLoops(ir, depth - 1, std::move(state), increment);
  }
  return loop.finish(state);
}

// Builds one program of the given shape and returns its builder.
std::unique_ptr<ProgramIRBuilder> BuildProgram(const Shape& shape) {
  auto ir = std::make_unique<ProgramIRBuilder>();
  std::vector<ValueID> varyings = {};
  for (int index = 0; index < shape.varyings; ++index) {
    varyings.push_back(ir->AddVarying({Indexed("v", index), SLType::Float4, Precision::High,
                                       static_cast<uint32_t>(index), false}));
  }
  std::vector<ValueID> uniforms = {};
  for (int index = 0; index < shape.uniforms; ++index) {
    uniforms.push_back(ir->AddUniform(
        {Indexed("u", index), SLType::Float4, Precision::High, ShaderStage::Fragment, 1}));
  }

  ir->SetStage(ShaderStage::Vertex);
  const auto attribute = ir->AddAttribute({"aPosition", SLType::Float2, Precision::High, 0});
  const auto zero = ir->CreateConstant(0.0f);
  const auto one = ir->CreateConstant(1.0f);
  ir->StorePosition(ir->CreateConstruct(SLType::Float4, {attribute, zero, one}));
  const auto red = ir->CreateConstruct(SLType::Float4, {one, zero, zero, one});
  for (const auto varying : varyings) {
    ir->StoreVarying(varying, red);
  }

  ir->SetStage(ShaderStage::Fragment);
  std::vector<ValueID> sources = {};
  sources.insert(sources.end(), uniforms.begin(), uniforms.end());
  sources.insert(sources.end(), varyings.begin(), varyings.end());
  if (sources.empty()) {
    sources.push_back(Splat(ir.get(), 0.5f));
  }
  auto sourceAt = [&](int index) { return sources[static_cast<size_t>(index) % sources.size()]; };

  ValueID result = INVALID_VALUE_ID;
  const std::string name = shape.name;
  if (name == "straight") {
    // A balanced tree, not a chain: the printer spells an expression by recursing once per
    // nesting level, so a chain thousands deep would measure the stack instead of the chain.
    std::vector<ValueID> level = {};
    for (int step = 0; step <= shape.steps; ++step) {
      level.push_back(sourceAt(step));
    }
    while (level.size() > 1) {
      std::vector<ValueID> next = {};
      for (size_t index = 0; index + 1 < level.size(); index += 2) {
        next.push_back(ir->CreateBinary(IRBinaryOp::Add, level[index], level[index + 1]));
      }
      if (level.size() % 2 == 1) {
        next.push_back(level.back());
      }
      level.swap(next);
    }
    result = level.front();
  } else if (name == "nested") {
    std::vector<ValueID> history(static_cast<size_t>(shape.history), sourceAt(0));
    auto sums = NestedLoops(ir.get(), shape.depth,
                            std::vector<ValueID>(static_cast<size_t>(shape.steps), sourceAt(0)),
                            sourceAt(1));
    result = sums.at(0);
    for (size_t i = 1; i < sums.size(); ++i) {
      result = ir->CreateBinary(IRBinaryOp::Add, result, sums[i]);
    }
  } else if (name == "loop") {
    ProgramIRBuilder::Region loop(ir.get(), ir->CreateIntConstant(0),
                                  ir->CreateIntConstant(shape.steps), ir->CreateIntConstant(1),
                                  "index", {Splat(ir.get(), 0.f)});
    auto sum = loop.argument(0);
    for (int i = 0; i < shape.steps; ++i) sum = ir->CreateBinary(IRBinaryOp::Add, sum, sourceAt(i));
    result = loop.finish({sum}).at(0);
  } else if (name == "branch") {
    std::vector<ValueID> inputs;
    for (int i = 0; i < shape.steps; ++i) inputs.push_back(Splat(ir.get(), 0.f));
    ProgramIRBuilder::Region branch(ir.get(), IRConditionOp::NotEqual, ir->CreateConstant(1.f),
                                    ir->CreateConstant(0.f), inputs);
    for (size_t i = 0; i < inputs.size(); ++i)
      inputs[i] = ir->CreateBinary(IRBinaryOp::Add, inputs[i], sourceAt(static_cast<int>(i)));
    auto merged = branch.finish(inputs);
    result = merged.empty() ? Splat(ir.get(), 0.f) : merged.front();
  } else {
    // interface: every uniform and varying is read exactly once.
    result = Splat(ir.get(), 0.0f);
    for (const auto source : sources) {
      result = ir->CreateBinary(IRBinaryOp::Add, result, source);
    }
  }
  ir->StoreColorOutput(result);
  return ir;
}

struct Timings {
  double build = 0;
  double validate = 0;
  double print = 0;
  size_t nodes = 0;
  size_t operands = 0;
  size_t loopArgs = 0;
  size_t bytes = 0;
  double total() const {
    return build + validate + print;
  }
};

bool RunOnce(const Shape& shape, Timings* timings) {
  auto start = Clock::now();
  auto ir = BuildProgram(shape);
  timings->build = MsSince(start);
  if (ir->Failed()) {
    return false;
  }
  timings->nodes = ir->IR().vertex.nodes.size() + ir->IR().fragment.nodes.size();

  const auto& fragment = ir->IR().fragment;
  timings->operands = ir->IR().vertex.operandPool.size() + fragment.operandPool.size();
  for (const auto& node : fragment.nodes) {
    timings->loopArgs += node.kind == IRNodeKind::LoopArg;
  }
  start = Clock::now();
  std::string error = {};
  if (!ValidateProgramIR(ir->IR(), &error)) {
    return false;
  }
  timings->validate = MsSince(start);

  start = Clock::now();
  std::string vertexBody = {};
  std::string fragmentBody = {};
  std::string printError = {};
  if (!ProgramBodyPrinter::Print(ir->IR(), GLSLPrinter::Dialect(false), &vertexBody, &fragmentBody,
                                 &printError)) {
    return false;
  }
  timings->print = MsSince(start);
  timings->bytes = vertexBody.size() + fragmentBody.size();
  return true;
}

}  // namespace

TEST(ProgramChainBenchmark, DISABLED_WholeChainCost) {
  const int repeats = 15;
  std::vector<Shape> shapes = {
      {"straight", 16, 4, 2},       {"straight", 128, 4, 2},    {"straight", 1024, 4, 2},
      {"straight", 8192, 4, 2},     {"loop", 16, 4, 2},         {"loop", 128, 4, 2},
      {"loop", 1024, 4, 2},         {"loop", 4096, 4, 2},       {"branch", 16, 4, 2},
      {"branch", 60, 4, 2},         {"branch", 120, 4, 2},      {"branch", 240, 4, 2},
      {"interface", 0, 16, 16},     {"interface", 0, 128, 128}, {"interface", 0, 512, 512},
      {"interface", 0, 2048, 2048},
  };
  for (int history : {0, 1, 8, 16, 30, 31, 32, 128}) {
    for (int states : {1, 4}) {
      for (int depth : {1, 2, 4}) {
        shapes.push_back({"nested", states, 4, 2, history, depth});
      }
    }
  }
  std::printf(
      "shape,steps,uniforms,history,depth,nodes,operands,loopArgs,bytes,build_us,"
      "validate_us,print_us,total_us,ns_per_node\n");
  for (const auto& shape : shapes) {
    std::vector<Timings> all = {};
    for (int repeat = 0; repeat < repeats; ++repeat) {
      Timings timings = {};
      ASSERT_TRUE(RunOnce(shape, &timings)) << shape.name << " " << shape.steps;
      all.push_back(timings);
    }
    std::sort(all.begin(), all.end(), [](const Timings& left, const Timings& right) {
      return left.total() < right.total();
    });
    const auto& median = all[all.size() / 2];
    const double perNode = median.nodes == 0 ? 0.0 : median.total() * 1e6 / median.nodes;
    if (shape.depth > 0) {
      ASSERT_EQ(median.loopArgs, static_cast<size_t>(shape.steps * shape.depth));
    }
    std::printf("%s,%d,%d,%d,%d,%zu,%zu,%zu,%zu,%.3f,%.3f,%.3f,%.3f,%.1f\n", shape.name,
                shape.steps, shape.uniforms, shape.history, shape.depth, median.nodes,
                median.operands, median.loopArgs, median.bytes, median.build * 1000,
                median.validate * 1000, median.print * 1000, median.total() * 1000, perNode);
  }
}

}  // namespace tgfx
