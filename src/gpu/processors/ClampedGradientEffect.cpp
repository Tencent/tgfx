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

#include "ClampedGradientEffect.h"
#include "GeneratedOps.gen.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderCaps.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/ConicGradientLayout.h"
#include "gpu/processors/DiamondGradientLayout.h"
#include "gpu/processors/DualIntervalGradientColorizer.h"
#include "gpu/processors/LinearGradientLayout.h"
#include "gpu/processors/RadialGradientLayout.h"
#include "gpu/processors/SingleIntervalGradientColorizer.h"
#include "gpu/processors/TextureGradientColorizer.h"
#include "gpu/processors/UnrolledBinaryGradientColorizer.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float4, leftBorderColor), (Float4, rightBorderColor))

}  // namespace

ClampedGradientEffect::ClampedGradientEffect(PlacementPtr<FragmentProcessor> colorizer,
                                             PlacementPtr<FragmentProcessor> gradLayout,
                                             Color leftBorderColor, Color rightBorderColor)
    : FragmentProcessor(ClassID()), leftBorderColor(leftBorderColor),
      rightBorderColor(rightBorderColor) {
  colorizerIndex = registerChildProcessor(std::move(colorizer));
  gradLayoutIndex = registerChildProcessor(std::move(gradLayout));
}

PlacementPtr<ClampedGradientEffect> ClampedGradientEffect::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> colorizer,
    PlacementPtr<FragmentProcessor> gradLayout, Color leftBorderColor, Color rightBorderColor) {
  return allocator->make<ClampedGradientEffect>(std::move(colorizer), std::move(gradLayout),
                                                leftBorderColor, rightBorderColor);
}

void ClampedGradientEffect::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto p = FParameters::declare(e.ir);
  const auto& leftBorder = p.leftBorderColor;
  const auto& rightBorder = p.rightBorderColor;
  // Both children emit once (their declarations and IR blocks); the boundary selection, the
  // premultiply and the input modulation all live in the shared function the call below records.
  // Note: the IR route evaluates the colorizer on border fragments too (the call's arguments are
  // values, not lazily-evaluated branches) — the colorizer's own subset clamp keeps the read in
  // bounds. The WebGPU uniform-control-flow form is a phase-4 concern.
  const auto tValue = emitChildIR(gradLayoutIndex, "_child1", args, INVALID_VALUE_ID);
  const auto colorizedValue = emitChildIR(colorizerIndex, "_child0", args, tValue);
  // The bounds come from this processor's own uniforms: the operator's declared pair would be a
  // second set nothing uploads, and the call would read zeros.
  e.out(ClampedGradientOp::Emit(e.ir, Value<Float4>::Make(e.ir, tValue),
                                Value<Float4>::Make(e.ir, colorizedValue), e.input(), leftBorder,
                                rightBorder));
}

void ClampedGradientEffect::onSetData(UniformData* /*vertexUniformData*/,
                                      UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.leftBorderColor = {leftBorderColor.red, leftBorderColor.green, leftBorderColor.blue,
                       leftBorderColor.alpha};
  p.rightBorderColor = {rightBorderColor.red, rightBorderColor.green, rightBorderColor.blue,
                        rightBorderColor.alpha};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
