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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "layers/processors/GlassUDFTentBlurFragmentProcessor.h"
#include "GeneratedOperators.h"
#include "core/utils/Log.h"
#include "gpu/processors/TiledTextureEffect.h"

namespace tgfx {

// Returns the shader expression for sampling a child at a coord offset by the tent kernel.
// "offset" and "offsetValue" are shader variables declared in the emitted code.
PlacementPtr<FragmentProcessor> GlassUDFTentBlurFragmentProcessor::Make(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> fineSource,
    PlacementPtr<FragmentProcessor> coarseSource, float fineRadius, float coarseRadius,
    GlassUDFBlurDirection direction, int maxRadius, bool inputIsPacked, GlassUDFField field) {
  if (allocator == nullptr) {
    return nullptr;
  }
  bool usesFine = field == GlassUDFField::Refraction;
  if (usesFine && (fineSource == nullptr || fineRadius <= 0.0f)) {
    return nullptr;
  }
  if (!usesFine && (coarseSource == nullptr || coarseRadius <= 0.0f)) {
    return nullptr;
  }
  if (maxRadius < 1) {
    return nullptr;
  }
  return allocator->make<GlassUDFTentBlurFragmentProcessor>(
      std::move(fineSource), std::move(coarseSource), fineRadius, coarseRadius, direction,
      maxRadius, inputIsPacked, field);
}

GlassUDFTentBlurFragmentProcessor::GlassUDFTentBlurFragmentProcessor(
    PlacementPtr<FragmentProcessor> fineSource, PlacementPtr<FragmentProcessor> coarseSource,
    float fineRadius, float coarseRadius, GlassUDFBlurDirection direction, int maxRadius,
    bool inputIsPacked, GlassUDFField field)
    : FragmentProcessor(ClassID()), fineRadius(fineRadius), coarseRadius(coarseRadius),
      direction(direction), maxRadius(maxRadius), inputIsPacked(inputIsPacked), field(field) {
  // The lowered node reads its source off child 0 (see lowerToAOT), so the active source is the
  // one registered child either way.
  if (field == GlassUDFField::EdgeLight) {
    registerChildProcessor(std::move(coarseSource));
  } else {
    registerChildProcessor(std::move(fineSource));
  }
}

void GlassUDFTentBlurFragmentProcessor::emitCode(EmitArgs& args) const {
  if (args.outputValue == INVALID_VALUE_ID || args.textureSamplers == nullptr ||
      args.transformedCoords == nullptr) {
    args.irBuilder->ReportMissing("output value");
    return;
  }
  auto childSamplers = args.textureSamplers->childInputs(0);
  auto childCoords = args.transformedCoords->childInputs(0);
  const auto* child = childProcessor(0);
  if (child == nullptr || child->numChildProcessors() != 0 || childSamplers.count() != 1 ||
      childCoords.count() < 1 || childCoords[0].type() != SLType::Float2) {
    args.irBuilder->MarkFailed("the UDF tent blur child input is not a single vec2 texture read");
    return;
  }
  auto ir = args.irBuilder;
  const auto samplerValue = args.samplerValue(childSamplers[0]);
  const auto texCoord = childCoords[0].value();
  if (samplerValue == INVALID_VALUE_ID || texCoord == INVALID_VALUE_ID) {
    args.irBuilder->MarkFailed("the UDF tent blur sampler or coordinate has no IR value");
    return;
  }
  // The kernel reads the radius and the step.
  const auto radiusValue = ir->AddOpUniform("Radius", SLType::Float, ShaderStage::Fragment);
  const auto stepValue = ir->AddOpUniform("Step", SLType::Float2, ShaderStage::Fragment);
  const int32_t maxRadiusInt = static_cast<int32_t>(maxRadius);
  const int32_t refractionPacked = (field == GlassUDFField::Refraction && inputIsPacked) ? 1 : 0;
  const int32_t edgeLight = field == GlassUDFField::EdgeLight ? 1 : 0;
  const auto packedValue = ir->CreateIntConstant(refractionPacked);
  const auto edgeLightValue = ir->CreateIntConstant(edgeLight);

  // The source is one texture read, and the kernel reads it tap by tap the way its own texture
  // effect would: a plain read samples directly, and a tiled read (repeat, mirror,
  // clamp-to-border) goes through the shared tiling functions, so the border handling and the
  // seam blend are applied at every merged tap. That is the only form the kernel takes. A source
  // whose sampling those functions cannot describe (mipmaps, a nearest border, a strict or
  // alpha-only read) is refused: reading it as a bare texture would silently drop its sampling.
  args.fragBuilder->onBeforeChildProcEmitCode(child);
  FragmentProcessor::TiledReadDescription tiled = {};
  const bool described = child->describeTiledRead(args, childSamplers[0], &tiled);
  args.fragBuilder->onAfterChildProcEmitCode();
  const bool plainRead = described && tiled.plainRead;
  const bool tiledRead = described && !tiled.plainRead;
  if (!plainRead && !tiledRead) {
    LOGE("GlassUDF: the tent blur source has a sampling the kernel cannot read per tap");
    args.irBuilder->MarkFailed("the UDF tent blur source sampling is not a plain or tiled read");
    return;
  }
  const auto one = ir->CreateConstant(1.0f);
  const auto one2 = ir->CreateConstruct(SLType::Float2, {one, one});
  const auto zero = ir->CreateConstant(0.0f);
  const auto zero4 = ir->CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
  // Only the uniforms the sampling mode uses are registered (a clamp-to-border read registers no
  // subset, a repeat read no clamp); the kernel leaves the unused slots alone, so they carry
  // zeros. A plain read registers none of them.
  const auto subsetValue = tiled.subset != INVALID_VALUE_ID ? tiled.subset : zero4;
  const auto clampValue = tiled.clamp != INVALID_VALUE_ID ? tiled.clamp : zero4;
  const auto dimensionValue = tiled.dimensions != INVALID_VALUE_ID ? tiled.dimensions : one2;
  // The flags mirror TiledReadDescription's own derivation (GLSLTiledTextureEffect.cpp): seam
  // blend for the repeat modes, border pass for the linear border modes only.
  const auto seamFlags = TiledFlags(TiledReadFlag::RepeatX) | TiledFlags(TiledReadFlag::RepeatY);
  const auto borderFlags =
      TiledFlags(TiledReadFlag::BorderLinearX) | TiledFlags(TiledReadFlag::BorderLinearY);
  const int32_t seamBlend = (tiled.flags & seamFlags) != 0 ? 1 : 0;
  const int32_t borderPass = (tiled.flags & borderFlags) != 0 ? 1 : 0;
  const auto result = GlassUDFTentBlurOp::Emit(
      ir, samplerValue, texCoord, radiusValue, stepValue, ir->CreateIntConstant(maxRadiusInt),
      packedValue, edgeLightValue, ir->CreateIntConstant(plainRead ? 0 : 1),
      ir->CreateIntConstant(static_cast<int32_t>(tiled.shaderModeX)),
      ir->CreateIntConstant(static_cast<int32_t>(tiled.shaderModeY)), subsetValue, clampValue,
      dimensionValue, ir->CreateIntConstant(seamBlend), ir->CreateIntConstant(borderPass));
  if (result == INVALID_VALUE_ID) {
    args.irBuilder->MarkFailed("the UDF tent blur call could not be recorded");
    return;
  }
  ir->StoreOutput(args.outputValue, result);
}

void GlassUDFTentBlurFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                                  UniformData* fragmentUniformData) const {
  auto processor = childProcessor(0);
  Point stepVectors[] = {{0, 0}, {1, 0}};
  if (direction == GlassUDFBlurDirection::Vertical) {
    stepVectors[1] = {0, 1};
  }

  DEBUG_ASSERT(processor->numCoordTransforms() == 1);
  auto transform = processor->coordTransform(0);
  auto matrix = transform->getTotalMatrix();
  matrix.mapPoints(stepVectors, 2);
  Point step = stepVectors[1] - stepVectors[0];
  fragmentUniformData->setData("Radius",
                               field == GlassUDFField::Refraction ? fineRadius : coarseRadius);
  fragmentUniformData->setData("Step", std::array<float, 2>{step.x, step.y});
}

void GlassUDFTentBlurFragmentProcessor::onComputeProcessorKey(BytesKey* key) const {
  key->write(maxRadius);
  key->write(static_cast<uint32_t>(field));
  key->write(static_cast<uint32_t>(inputIsPacked));
}

}  // namespace tgfx
