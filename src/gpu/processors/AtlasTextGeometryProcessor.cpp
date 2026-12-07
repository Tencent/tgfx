/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "AtlasTextGeometryProcessor.h"
#include "GeneratedOps.gen.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ShaderBindingContract.h"
#include "gpu/VaryingHandler.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {

AtlasTextGeometryProcessor::AtlasTextGeometryProcessor(std::shared_ptr<TextureProxy> textureProxy,
                                                       AAType aa,
                                                       std::optional<PMColor> commonColor,
                                                       const SamplingOptions& sampling)
    : GeometryProcessor(ClassID()), textureProxy(std::move(textureProxy)), commonColor(commonColor),
      samplerState(sampling) {
  position = {"aPosition", VertexFormat::Float2};
  if (aa == AAType::Coverage) {
    coverage = {"inCoverage", VertexFormat::Float};
  }
  maskCoord = {"maskCoord", VertexFormat::Float2};
  if (!commonColor.has_value()) {
    color = {"inColor", VertexFormat::UByte4Normalized};
  }
  setVertexAttributes(&position, 4);
  textures.emplace_back(this->textureProxy->getTextureView()->getTexture());
  setTextureSamplerCount(textures.size());
}
void AtlasTextGeometryProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t flags = aa == AAType::Coverage ? 1 : 0;
  flags |= commonColor.has_value() ? 2 : 0;
  flags |= textureProxy->isAlphaOnly() ? 4 : 0;
  bytesKey->write(flags);
}

PlacementPtr<AtlasTextGeometryProcessor> AtlasTextGeometryProcessor::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> textureProxy, AAType aa,
    std::optional<PMColor> commonColor, const SamplingOptions& sampling) {
  return allocator->make<AtlasTextGeometryProcessor>(std::move(textureProxy), aa, commonColor,
                                                     sampling);
}

void AtlasTextGeometryProcessor::emitCode(EmitArgs& args) const {
  auto varyingHandler = args.varyingHandler;
  auto programBuilder = args.programBuilder;

  auto& ctx = args.ctx;
  auto vertexParams = FVertexParameters::declare(ctx.ir);
  auto samplerVarying = varyingHandler->addVarying("textureCoords", Float2{});
  emitTransforms(args, ctx.coordAttribute(ShaderVar(position)));

  Varying coverageVar = {};
  if (aa == AAType::Coverage) {
    coverageVar = varyingHandler->addVarying("Coverage", Float1{});
  }

  Varying colorVar = {};
  auto colorValue = Value<Float4>();
  if (commonColor.has_value()) {
    colorValue = FFragmentParameters::declare(ctx.ir).Color;
  } else {
    colorVar = varyingHandler->addVarying(COLOR, Float4{});
  }
  auto textureView = textureProxy->getTextureView();
  DEBUG_ASSERT(textureView != nullptr);
  DEBUG_ASSERT(textureView->getTexture() != nullptr);
  auto samplerHandle = programBuilder->makeSampler(textureView->getTexture(), "TextureSampler");

  // The IR route: the atlas coordinate multiply, the texture read and the two text operators as
  // SSA values. The finalize step pulls the operator function sources the IR references.
  // atlasCoord = maskCoord * atlasSize (the varying the texture read samples through).
  const auto atlasCoord = ctx.attribute2(ShaderVar(maskCoord)) * vertexParams.atlasSizeInv;
  const auto textureCoordsVarying = ctx.varying2("textureCoords");
  ctx.ir->StoreVarying({ValueAccess::Id(textureCoordsVarying), ""}, ValueAccess::Id(atlasCoord));
  if (aa == AAType::Coverage) {
    args.ctx.varyingFrom(coverageVar, ShaderVar(coverage));
  }
  if (!commonColor.has_value()) {
    args.ctx.varyingFrom(colorVar, ShaderVar(color));
  }
  emitPositionIR(args, ShaderVar(position));
  ctx.toFragment();
  ctx.out(colorValue.valid() ? colorValue : ctx.varying4(COLOR));
  // The atlas is a mask, so the read carries its sampler's own channel swizzle.
  const auto textTexel = ctx.read(samplerHandle, textureCoordsVarying);
  ctx.outCoverage4(TextCoverageFromAlphaOp::Emit(ctx, textTexel));
  if (!textureView->isAlphaOnly()) {
    ctx.out(TextColorUnpremulOp::Emit(ctx, textTexel));
  }
}

void AtlasTextGeometryProcessor::setData(UniformData* vertexUniformData,
                                         UniformData* fragmentUniformData,
                                         FPCoordTransformIter* transformIter) const {
  auto atlasSizeInv = textureProxy->getTextureView()->getTextureCoord(1.f, 1.f);
  FVertexParameters vertexParams = {};
  vertexParams.atlasSizeInv = {atlasSizeInv.x, atlasSizeInv.y};
  vertexParams.upload(vertexUniformData);
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    FFragmentParameters params = {};
    params.Color = {commonColor->red, commonColor->green, commonColor->blue, commonColor->alpha};
    params.upload(fragmentUniformData);
  }
}

}  // namespace tgfx
