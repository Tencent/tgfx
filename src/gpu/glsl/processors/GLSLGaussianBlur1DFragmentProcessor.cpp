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

#include "gpu/ir/ProgramIREmit.h"
#include "GLSLGaussianBlur1DFragmentProcessor.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include "GeneratedOperators.h"

namespace tgfx {

// Returns the shader expression for sampling the child at a coord offset by the gaussian kernel.
// "offset" is a shader variable declared in the emitted code and "i" is the loop index.
// Emits the code that reads the half-kernel weight for the current loop offset into a "weight"
// variable. The slot and the lane inside it are picked with chains of compile-time indices rather
// than indexing the uniform array with abs(i) directly: SwiftShader miscompiles a dynamic index
// into a std140 uniform block array and silently reads zeros, which drops the blur.
PlacementPtr<FragmentProcessor> GaussianBlur1DFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> processor, float sigma,
    GaussianBlurDirection direction, float stepLength, int maxSigma) {
  if (!processor) {
    return nullptr;
  }
  if (maxSigma < 0) {
    return nullptr;
  }
  if (sigma <= 0 || stepLength <= 0 || !std::isfinite(sigma)) {
    return processor;
  }
  // The kernel table and the shader loop bound are dimensioned for maxSigma and sigma, so the
  // caller must respect both limits. Clamping here would silently mask contract violations.
  DEBUG_ASSERT(maxSigma <= MAX_KERNEL_RADIUS / 2);
  DEBUG_ASSERT(sigma <= static_cast<float>(maxSigma));

  return allocator->make<GLSLGaussianBlur1DFragmentProcessor>(std::move(processor), sigma,
                                                              direction, stepLength, maxSigma);
}

GLSLGaussianBlur1DFragmentProcessor::GLSLGaussianBlur1DFragmentProcessor(
    PlacementPtr<FragmentProcessor> processor, float sigma, GaussianBlurDirection direction,
    float stepLength, int maxSigma)
    : GaussianBlur1DFragmentProcessor(std::move(processor), sigma, direction, stepLength,
                                      maxSigma) {
}

void GLSLGaussianBlur1DFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto irForUniforms = args.irBuilder;

  // The normalized half-kernel weights are precomputed on the CPU and uploaded as this
  // processor's own uniform slots. The set registers for every program form (the linked call and
  // the inline loop both read it through tgfxKernelWeight), so it runs before the path split.
  const auto tapStepValue =
      irForUniforms->AddOpUniform("tapStep", SLType::Float2, ShaderStage::Fragment);
  const auto tapRadiusValue =
      irForUniforms->AddOpUniform("tapRadius", SLType::Int, ShaderStage::Fragment);
  ValueID kernelSlots[KERNEL_VEC4_COUNT] = {};
  for (int index = 0; index < KERNEL_VEC4_COUNT; ++index) {
    kernelSlots[index] = irForUniforms->AddOpUniform("kernelSlot" + std::to_string(index),
                                                     SLType::Float4, ShaderStage::Fragment);
  }

  // The tap loop expresses itself as one call when the child's whole composition is a single
  // shader-tiled texture read: gaussianBlur1D reproduces exactly that read through the same shared
  // mapping functions, so nothing of the child's semantics is dropped. Every other child keeps the
  // inline loop below. The function text is pulled only on the call path: its body reads the
  // generated uniforms, which only that path declares, so a pulled-but-unused body would not
  // compile.
  if (args.textureSamplers != nullptr && args.transformedCoords != nullptr) {
    const auto* child = childProcessor(0);
    auto childSamplers = args.textureSamplers->childInputs(0);
    auto childCoords = args.transformedCoords->childInputs(0);
    if (child != nullptr && child->numChildProcessors() == 0 && childSamplers.count() == 1 &&
        childCoords.count() >= 1) {
      fragBuilder->onBeforeChildProcEmitCode(child);
      FragmentProcessor::TiledReadDescription tiled = {};
      const bool described = child->describeTiledRead(args, childSamplers[0], &tiled);
      fragBuilder->onAfterChildProcEmitCode();
      const bool tiledRead = described && !tiled.plainRead;
      if (described &&
          (!tiledRead || (tiled.subset != INVALID_VALUE_ID && tiled.clamp != INVALID_VALUE_ID))) {
        if (args.outputValue == INVALID_VALUE_ID || childCoords[0].type() != SLType::Float2) {
          args.irBuilder->MarkFailed("the gaussian blur coordinate is not a vec2");
          return;
        }
        const auto samplerValue = args.samplerValue(childSamplers[0]);
        if (samplerValue == INVALID_VALUE_ID) {
          args.irBuilder->MarkFailed("the gaussian blur sampler has no IR value");
          return;
        }
        const auto zero = args.irBuilder->CreateConstant(0.0f);
        const auto one = args.irBuilder->CreateConstant(1.0f);
        const auto zero4 =
            args.irBuilder->CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
        const auto one2 = args.irBuilder->CreateConstruct(SLType::Float2, {one, one});
        // The child coordinate is the fragment input the coord transform declared, so its IR kind
        // is Varying (identified by the same mangled name the varying handler registered).
        const auto coordValue = args.irBuilder->InternValue(childCoords[0].name(), SLType::Float2,
                                                            Precision::High, IRValueKind::Varying);
        const auto subsetValue =
            tiledRead && tiled.subset != INVALID_VALUE_ID ? tiled.subset : zero4;
        const auto clampValue = tiledRead && tiled.clamp != INVALID_VALUE_ID ? tiled.clamp : zero4;
        const auto dimensionValue =
            tiledRead && tiled.dimensions != INVALID_VALUE_ID ? tiled.dimensions : one2;
        const int32_t modeX = tiledRead ? static_cast<int32_t>(tiled.shaderModeX) : 0;
        const int32_t modeY = tiledRead ? static_cast<int32_t>(tiled.shaderModeY) : 0;
        const int32_t tiledSource = modeX != 0 || modeY != 0 ? 1 : 0;
        // The flags mirror TiledReadDescription's own derivation (GLSLTiledTextureEffect.cpp):
        // seam blend for the repeat modes, border pass for the linear border modes only (nearest
        // reads happen in the shading path, not the border pass).
        const auto seamFlags =
            TiledFlags(TiledReadFlag::RepeatX) | TiledFlags(TiledReadFlag::RepeatY);
        const auto borderFlags =
            TiledFlags(TiledReadFlag::BorderLinearX) | TiledFlags(TiledReadFlag::BorderLinearY);
        const int32_t seamBlend = (tiled.flags & seamFlags) != 0 ? 1 : 0;
        const int32_t borderPass = (tiled.flags & borderFlags) != 0 ? 1 : 0;
        const auto result = GaussianBlur1DOp::Emit(
            args.irBuilder, samplerValue, coordValue, tapStepValue, tapRadiusValue, subsetValue,
            args.irBuilder->CreateIntConstant(0) /*subsetEnabled*/,
            args.irBuilder->CreateIntConstant(tiledSource),
            args.irBuilder->CreateIntConstant(modeX),
            args.irBuilder->CreateIntConstant(modeY), subsetValue, clampValue, dimensionValue,
            args.irBuilder->CreateIntConstant(seamBlend),
            args.irBuilder->CreateIntConstant(borderPass),
            kernelSlots[0], kernelSlots[1], kernelSlots[2], kernelSlots[3], kernelSlots[4],
            kernelSlots[5], kernelSlots[6], kernelSlots[7], kernelSlots[8], kernelSlots[9],
            kernelSlots[10], kernelSlots[11], kernelSlots[12], kernelSlots[13], kernelSlots[14],
            kernelSlots[15], kernelSlots[16]);
        if (result == INVALID_VALUE_ID) {
          args.irBuilder->MarkFailed("the gaussian blur call could not be recorded");
          return;
        }
        args.irBuilder->StoreOutput(args.outputValue, result);
        return;
      }
    }
  }

  // The slow path (any child that is not a single tiled read): a runtime loop over one child
  // evaluation, the same shape the text loop had. The child fires once inside the loop body;
  // its coordinate resolves through the tap coordinate local the loop updates each iteration.
  {

    if (args.transformedCoords != nullptr) {
      auto childCoords = args.transformedCoords->childInputs(0);
      if (childCoords.count() >= 1 && childCoords[0].type() == SLType::Float2) {
        auto ir = args.irBuilder;
        // The slow path reads the same uniforms the pre-split registration declared: the
        // step and radius values flow in as arguments.
        const auto baseCoord = ir->InternValue(childCoords[0].name(), SLType::Float2,
                                               Precision::High, IRValueKind::Varying);
        const std::string baseCoordName = childCoords[0].name();
        const auto sumValue = emitWeightedTapLoop(
            ir, baseCoord, tapStepValue, tapRadiusValue, kernelSlots, baseCoordName,
            [&](ValueID /*tapCoordValue*/, const std::string& tapCoordName) -> ValueID {
              std::string childName = "blurTapChild";
              return emitChildIR(
                  0, &childName, args, INVALID_VALUE_ID,
                  [&tapCoordName](std::string_view) -> std::string { return tapCoordName; });
            });
        if (sumValue != INVALID_VALUE_ID && args.outputValue != INVALID_VALUE_ID) {
          ir->StoreOutput(args.outputValue, sumValue);
          return;
        }
      }
    }
    args.irBuilder->MarkFailed("the gaussian blur slow path cannot express this child");
    return;
  }
}

void GLSLGaussianBlur1DFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                                    UniformData* fragmentUniformData) const {
  auto processor = childProcessor(0);
  Point stepVectors[] = {{0, 0}, {stepLength, 0}};
  if (direction == GaussianBlurDirection::Vertical) {
    stepVectors[1] = {0, stepLength};
  }

  DEBUG_ASSERT(processor->numCoordTransforms() == 1);
  auto transform = processor->coordTransform(0);
  auto matrix = transform->getTotalMatrix();
  matrix.mapPoints(stepVectors, 2);
  Point step = stepVectors[1] - stepVectors[0];

  // One uniform set serves both program forms: the kernel slots the shared weight function reads,
  // plus the step and radius.
  const auto packed = packedKernel();
  for (int index = 0; index < KERNEL_VEC4_COUNT; ++index) {
    const size_t offset = static_cast<size_t>(index) * 4;
    fragmentUniformData->setData(
        "kernelSlot" + std::to_string(index),
        std::array<float, 4>{packed[offset], packed[offset + 1], packed[offset + 2],
                             packed[offset + 3]});
  }
  fragmentUniformData->setData("tapStep", std::array<float, 2>{step.x, step.y});
  fragmentUniformData->setData("tapRadius", getKernelRadius());
}
}  // namespace tgfx
