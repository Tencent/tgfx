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

#include "GLSLClampedGradientEffect.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderCaps.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/ClampedGradientOp.h"

namespace tgfx {
PlacementPtr<ClampedGradientEffect> ClampedGradientEffect::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> colorizer,
    PlacementPtr<FragmentProcessor> gradLayout, Color leftBorderColor, Color rightBorderColor) {
  return allocator->make<GLSLClampedGradientEffect>(std::move(colorizer), std::move(gradLayout),
                                                    leftBorderColor, rightBorderColor);
}

GLSLClampedGradientEffect::GLSLClampedGradientEffect(PlacementPtr<FragmentProcessor> colorizer,
                                                     PlacementPtr<FragmentProcessor> gradLayout,
                                                     Color leftBorderColor, Color rightBorderColor)
    : ClampedGradientEffect(std::move(colorizer), std::move(gradLayout), leftBorderColor,
                            rightBorderColor) {
}

void GLSLClampedGradientEffect::emitCode(EmitArgs& args) const {
  const auto leftBorderUniform = FragmentUniform(args.irBuilder, "leftBorderColor", SLType::Float4);
  const auto rightBorderUniform =
      FragmentUniform(args.irBuilder, "rightBorderColor", SLType::Float4);
  // Both children emit once (their declarations and IR blocks); the boundary selection, the
  // premultiply and the input modulation all live in the shared function the call below records.
  // Note: the IR route evaluates the colorizer on border fragments too (the call's arguments are
  // values, not lazily-evaluated branches) — the colorizer's own subset clamp keeps the read in
  // bounds. The WebGPU uniform-control-flow form is a phase-4 concern.
  const auto tValue = emitChildIR(gradLayoutIndex, "_child1", args, INVALID_VALUE_ID);
  const auto colorizedValue = emitChildIR(colorizerIndex, "_child0", args, tValue);
  if (tValue != INVALID_VALUE_ID && colorizedValue != INVALID_VALUE_ID &&
      args.inputValue != INVALID_VALUE_ID && args.outputValue != INVALID_VALUE_ID) {
    // The bounds come from this processor's own uniforms: the operator's declared pair would be a
    // second set nothing uploads, and the call would read zeros.
    auto ir = args.irBuilder;
    const auto leftBorderValue = leftBorderUniform;
    const auto rightBorderValue = rightBorderUniform;
    const auto result = ClampedGradientOp::Emit(ir, Value<Float4>::Make(ir, tValue),
                                                Value<Float4>::Make(ir, colorizedValue),
                                                Value<Float4>::Make(ir, args.inputValue),
                                                Value<Float4>::Make(ir, leftBorderValue),
                                                Value<Float4>::Make(ir, rightBorderValue))
                            .id();
    if (result == INVALID_VALUE_ID) {
      ir->MarkFailed("the clamped gradient could not be recorded");
      return;
    }
    ir->StoreOutput(args.outputValue, result);
  }
}

void GLSLClampedGradientEffect::onSetData(UniformData* /*vertexUniformData*/,
                                          UniformData* fragmentUniformData) const {
  fragmentUniformData->setData("leftBorderColor",
                               std::array<float, 4>{leftBorderColor.red, leftBorderColor.green,
                                                    leftBorderColor.blue, leftBorderColor.alpha});
  fragmentUniformData->setData("rightBorderColor",
                               std::array<float, 4>{rightBorderColor.red, rightBorderColor.green,
                                                    rightBorderColor.blue, rightBorderColor.alpha});
}
}  // namespace tgfx
