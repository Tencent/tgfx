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
  // Both program forms read the radius and the step, so they register before the path split.
  const auto radiusValue = ir->AddOpUniform("Radius", SLType::Float, ShaderStage::Fragment);
  const auto stepValue = ir->AddOpUniform("Step", SLType::Float2, ShaderStage::Fragment);
  const int32_t maxRadiusInt = static_cast<int32_t>(maxRadius);
  const int32_t refractionPacked = (field == GlassUDFField::Refraction && inputIsPacked) ? 1 : 0;
  const int32_t edgeLight = field == GlassUDFField::EdgeLight ? 1 : 0;
  const auto packedValue = ir->CreateIntConstant(refractionPacked);
  const auto edgeLightValue = ir->CreateIntConstant(edgeLight);

  // The fast path: the child is one shader-tiled texture read, and the kernel reproduces that
  // read tap by tap through the shared tiling functions, so nothing of the child's semantics is
  // dropped. Every other child (clamp-to-border, mipmaps, a plain read) keeps the per-tap child
  // evaluation below, the shape the text route had: a bare texture() here would drop that
  // sampling's border handling.
  args.fragBuilder->onBeforeChildProcEmitCode(child);
  FragmentProcessor::TiledReadDescription tiled = {};
  const bool described = child->describeTiledRead(args, childSamplers[0], &tiled);
  args.fragBuilder->onAfterChildProcEmitCode();
  const bool tiledRead = described && !tiled.plainRead;
  // A plain read (no tiling on either axis, or hardware clamp on both) is the bare texture read
  // the kernel has always made; nothing of the child's semantics is dropped by it.
  const bool plainRead = described && tiled.plainRead;
  if ((plainRead || (tiledRead && tiled.subset != INVALID_VALUE_ID &&
                     tiled.clamp != INVALID_VALUE_ID))) {
    const auto one = ir->CreateConstant(1.0f);
    const auto one2 = ir->CreateConstruct(SLType::Float2, {one, one});
    const auto zero = ir->CreateConstant(0.0f);
    const auto zero4 = ir->CreateConstruct(SLType::Float4, {zero, zero, zero, zero});
    // A plain read registers no tiling uniforms; the kernel ignores the slots when tiledSource is
    // off, so they carry zeros.
    const auto subsetValue = plainRead ? zero4 : tiled.subset;
    const auto clampValue = plainRead ? zero4 : tiled.clamp;
    const auto dimensionValue =
        tiled.dimensions != INVALID_VALUE_ID ? tiled.dimensions : one2;
    // The flags mirror TiledReadDescription's own derivation (GLSLTiledTextureEffect.cpp): seam
    // blend for the repeat modes, border pass for the linear border modes only.
    const auto seamFlags =
        TiledFlags(TiledReadFlag::RepeatX) | TiledFlags(TiledReadFlag::RepeatY);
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
    if (result != INVALID_VALUE_ID) {
      ir->StoreOutput(args.outputValue, result);
      return;
    }
    args.irBuilder->MarkFailed("the UDF tent blur call could not be recorded");
    return;
  }

  // The slow path: every integer tap of the tent kernel, the child evaluated at each one. The
  // kernel is symmetric and zero past the radius, so the pairwise merge of the fast path is not
  // needed for the value: the taps outside the radius add nothing.
  const auto sumVar = ir->CreateValue(SLType::Float, Precision::High, IRValueKind::Local,
                                      "udfTentSum");
  const auto totalVar = ir->CreateValue(SLType::Float, Precision::High, IRValueKind::Local,
                                        "udfTentTotal");
  const auto zero = ir->CreateConstant(0.0f);
  ir->Assign({sumVar, ""}, zero);
  ir->Assign({totalVar, ""}, zero);
  const auto intZero = ir->CreateIntConstant(0);
  const auto intOne = ir->CreateIntConstant(1);
  const auto radiusInt = ir->CreateConvert(radiusValue, SLType::Int);
  const auto lastTap = ir->CreateBinary(IRBinaryOp::Add, SLType::Int, radiusInt, intOne);
  const auto firstTap = ir->CreateBinary(IRBinaryOp::Sub, SLType::Int, intZero, lastTap);
  const auto baseCoordName = childCoords[0].name();
  {
    ProgramIRBuilder::ForScope tapLoop(ir, "udfTentIndex", firstTap, lastTap, intOne);
    const auto indexValue =
        ir->InternValue("udfTentIndex", SLType::Int, Precision::High, IRValueKind::Local);
    const auto indexFloat = ir->CreateConvert(indexValue, SLType::Float);
    const auto scaled = ir->CreateBinary(IRBinaryOp::Mul, SLType::Float2, stepValue, indexFloat);
    const auto tapCoordValue =
        ir->CreateBinary(IRBinaryOp::Add, SLType::Float2, texCoord, scaled);
    const std::string tapCoordName = baseCoordName + "Tap";
    const auto tapCoordVar =
        ir->CreateValue(SLType::Float2, Precision::High, IRValueKind::Local, tapCoordName);
    ir->Assign({tapCoordVar, ""}, tapCoordValue);
    // The child evaluates once, at the tap coordinate (the name bridges into the child's
    // coordinate lookup).
    std::string childName = "udfTentTapChild";
    const auto childValue =
        emitChildIR(0, &childName, args, INVALID_VALUE_ID,
                    [&tapCoordName](std::string_view) -> std::string { return tapCoordName; });
    if (childValue == INVALID_VALUE_ID) {
      args.irBuilder->MarkFailed("the UDF tent blur child could not be evaluated per tap");
      return;
    }
    const auto weight = GlassUDFTapWeightOp::Emit(ir, radiusValue, indexFloat);
    const auto decoded = GlassUDFDecodeOp::Emit(ir, childValue, packedValue);
    const auto weighted = ir->CreateBinary(IRBinaryOp::Mul, SLType::Float, decoded, weight);
    ir->Assign({sumVar, ""},
               ir->CreateBinary(IRBinaryOp::Add, SLType::Float, sumVar, weighted));
    ir->Assign({totalVar, ""},
               ir->CreateBinary(IRBinaryOp::Add, SLType::Float, totalVar, weight));
  }
  const auto result = GlassUDFResultOp::Emit(ir, sumVar, totalVar, edgeLightValue);
  if (result == INVALID_VALUE_ID) {
    args.irBuilder->MarkFailed("the UDF tent blur result could not be recorded");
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
