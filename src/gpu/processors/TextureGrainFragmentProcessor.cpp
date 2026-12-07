/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/processors/TextureGrainFragmentProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/emit/OpValue.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/UniformStruct.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float1, Radius), (Float2, OffsetX), (Float2, OffsetY))

}  // namespace

TextureGrainFragmentProcessor::TextureGrainFragmentProcessor(
    PlacementPtr<FragmentProcessor> source, PlacementPtr<FragmentProcessor> originalSource,
    PlacementPtr<FragmentProcessor> noise, const TextureGrainParams& params, bool sourceAlphaOnly)
    : FragmentProcessor(ClassID()), params(params), sourceAlphaOnly(sourceAlphaOnly) {
  registerChildProcessor(std::move(source));
  if (originalSource != nullptr) {
    registerChildProcessor(std::move(originalSource));
  }
  registerChildProcessor(std::move(noise));
}

void TextureGrainFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = 0;
  if (params.preserveInputAlpha) {
    flags |= 1;
  }
  if (sourceAlphaOnly) {
    flags |= 2;
  }
  bytesKey->write(flags);
}

PlacementPtr<TextureGrainFragmentProcessor> TextureGrainFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> source,
    PlacementPtr<FragmentProcessor> originalSource, PlacementPtr<FragmentProcessor> noise,
    const TextureGrainParams& params, bool sourceAlphaOnly) {
  if (allocator == nullptr || source == nullptr || noise == nullptr ||
      params.preserveInputAlpha != (originalSource != nullptr)) {
    return nullptr;
  }
  return allocator->make<TextureGrainFragmentProcessor>(
      std::move(source), std::move(originalSource), std::move(noise), params, sourceAlphaOnly);
}

void TextureGrainFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  auto p = FParameters::declare(ir);

  // Every child reads solid white rather than the parent's input: the paint's modulation belongs to
  // this processor's own output, so a child that multiplied by it would square the alpha.
  const auto white = e.one().id();

  DEBUG_ASSERT(numChildProcessors() == (params.preserveInputAlpha ? 3 : 2));
  auto noiseIndex = numChildProcessors() - 1;
  const auto noiseColor =
      Value<Float4>::Make(ir, emitChildIR(noiseIndex, "textureGrainNoise", args, white));

  // The noise's own red and green channels scale the radius into a per-axis offset, and the child's
  // coordinate moves by the sum of the two scaled axes. The child keeps its own transform, so the
  // override carries that coordinate plus the offset rather than replacing it.
  const auto grainOffset = p.Radius * noiseColor.xy();
  const auto childOffset = grainOffset.x() * p.OffsetX + grainOffset.y() * p.OffsetY;
  const auto childCoords = args.transformedCoords->childInputs(0);
  const auto displacedCoord =
      (Value<Float2>::Make(ir, ProjectCoord2D(ir, childCoords[0])) + childOffset).id();

  const auto input = e.inputOrWhite();
  if (!params.preserveInputAlpha) {
    const auto displaced = Value<Float4>::Make(
        ir, emitChildIR(0, "textureGrainDisplaced", args, white, displacedCoord));
    e.out(sourceAlphaOnly ? displaced.aaaa() * input : displaced * input.aaaa());
    return;
  }

  // The original and displaced samples use separate child instances because emitting one child
  // twice would re-declare its uniforms under the same mangled names.
  const auto original =
      Value<Float4>::Make(ir, emitChildIR(0, "textureGrainOriginal", args, white));
  const auto displaced =
      Value<Float4>::Make(ir, emitChildIR(1, "textureGrainDisplaced", args, white, displacedCoord));
  // Keep this path single-exit: Vulkan needs the downstream xfer stage to write transparent
  // fragments instead of returning from main with an undefined fragment output.
  const auto originalAlpha = original.aaaa();
  const auto displacedAlpha = displaced.aaaa();
  const auto mixed = displaced * originalAlpha + original * (e.one() - displacedAlpha);
  const auto clippedAlpha = originalAlpha.x();
  const auto clippedRgb = Min(mixed.xyz(), e.splat<Float3>(clippedAlpha));
  e.out(sourceAlphaOnly
            ? originalAlpha * input
            : e.vec4(clippedRgb.x(), clippedRgb.y(), clippedRgb.z(), clippedAlpha) * input.aaaa());
}

void TextureGrainFragmentProcessor::onSetData(UniformData*,
                                              UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.Radius = params.radius * params.pixelsPerLocalUnit;

  auto sourceProcessor = childProcessor(0);
  DEBUG_ASSERT(sourceProcessor->numCoordTransforms() == 1);
  auto matrix = sourceProcessor->coordTransform(0)->getTotalMatrix();
  Point points[] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
  matrix.mapPoints(points, 3);
  p.OffsetX = {points[1].x - points[0].x, points[1].y - points[0].y};
  p.OffsetY = {points[2].x - points[0].x, points[2].y - points[0].y};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
