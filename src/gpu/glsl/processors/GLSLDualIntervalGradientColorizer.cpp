/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "GLSLDualIntervalGradientColorizer.h"
#include "GeneratedOperators.h"
#include "gpu/glsl/GLSLOperatorEmitter.h"

namespace tgfx {
PlacementPtr<DualIntervalGradientColorizer> DualIntervalGradientColorizer::Make(
    BlockAllocator* allocator, Color c0, Color c1, Color c2, Color c3, float threshold) {
  Color scale01;
  // Derive scale and biases from the 4 colors and threshold
  for (int i = 0; i < 4; ++i) {
    auto vc0 = c0[i];
    auto vc1 = c1[i];
    scale01[i] = (vc1 - vc0) / threshold;
  }
  // bias01 = c0

  Color scale23;
  Color bias23;
  for (int i = 0; i < 4; ++i) {
    auto vc2 = c2[i];
    auto vc3 = c3[i];
    scale23[i] = (vc3 - vc2) / (1 - threshold);
    bias23[i] = vc2 - threshold * scale23[i];
  }

  return allocator->make<GLSLDualIntervalGradientColorizer>(scale01, c0, scale23, bias23,
                                                            threshold);
}

GLSLDualIntervalGradientColorizer::GLSLDualIntervalGradientColorizer(Color scale01, Color bias01,
                                                                     Color scale23, Color bias23,
                                                                     float threshold)
    : DualIntervalGradientColorizer(scale01, bias01, scale23, bias23, threshold) {
}

void GLSLDualIntervalGradientColorizer::emitCode(EmitArgs& args) const {
  if (args.inputValue == INVALID_VALUE_ID || args.outputValue == INVALID_VALUE_ID) {
    args.irBuilder->ReportMissing("input or output value");
    return;
  }
  const auto t = args.irBuilder->CreateSwizzle(args.inputValue, "x");
  const auto stage = ShaderStage::Fragment;
  const auto scale01Value = args.irBuilder->AddOpUniform("scale01", SLType::Float4, stage);
  const auto bias01Value = args.irBuilder->AddOpUniform("bias01", SLType::Float4, stage);
  const auto scale23Value = args.irBuilder->AddOpUniform("scale23", SLType::Float4, stage);
  const auto bias23Value = args.irBuilder->AddOpUniform("bias23", SLType::Float4, stage);
  const auto thresholdValue = args.irBuilder->AddOpUniform("threshold", SLType::Float, stage);
  const auto result = DualGradientColorOp::Emit(args.irBuilder, t, scale01Value, bias01Value,
                                                scale23Value, bias23Value, thresholdValue);
  args.irBuilder->StoreOutput(args.outputValue, result);
  if (result == INVALID_VALUE_ID) {
    args.irBuilder->MarkFailed("the dual-interval colorizer could not be emitted");
    return;
  }
}

void GLSLDualIntervalGradientColorizer::onSetData(UniformData* /*vertexUniformData*/,
                                                  UniformData* fragmentUniformData) const {
  fragmentUniformData->setData(
      "scale01", std::array<float, 4>{scale01.red, scale01.green, scale01.blue, scale01.alpha});
  fragmentUniformData->setData(
      "bias01", std::array<float, 4>{bias01.red, bias01.green, bias01.blue, bias01.alpha});
  fragmentUniformData->setData(
      "scale23", std::array<float, 4>{scale23.red, scale23.green, scale23.blue, scale23.alpha});
  fragmentUniformData->setData(
      "bias23", std::array<float, 4>{bias23.red, bias23.green, bias23.blue, bias23.alpha});
  fragmentUniformData->setData("threshold", threshold);
}
}  // namespace tgfx
