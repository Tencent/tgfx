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

#include "GLSLAtlasTextGeometryProcessor.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/TextColorUnpremulOp.h"
#include "gpu/ops/TextCoverageFromAlphaOp.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char ATLAS_SIZE_INV[] = "atlasSizeInv";
constexpr char COLOR[] = "Color";
}  // namespace

PlacementPtr<AtlasTextGeometryProcessor> AtlasTextGeometryProcessor::Make(
    BlockAllocator* allocator, std::shared_ptr<TextureProxy> textureProxy, AAType aa,
    std::optional<PMColor> commonColor, const SamplingOptions& sampling) {
  return allocator->make<GLSLAtlasTextGeometryProcessor>(std::move(textureProxy), aa, commonColor,
                                                         sampling);
}

GLSLAtlasTextGeometryProcessor::GLSLAtlasTextGeometryProcessor(
    std::shared_ptr<TextureProxy> textureProxy, AAType aa, std::optional<PMColor> commonColor,
    const SamplingOptions& sampling)
    : AtlasTextGeometryProcessor(std::move(textureProxy), aa, commonColor, sampling) {
}

void GLSLAtlasTextGeometryProcessor::emitCode(EmitArgs& args) const {
  auto vertBuilder = args.vertBuilder;
  auto varyingHandler = args.varyingHandler;
  auto programBuilder = args.programBuilder;

  ValueID atlasUniform = INVALID_VALUE_ID;
  {

    atlasUniform =
        args.irBuilder->AddOpUniform(ATLAS_SIZE_INV, SLType::Float2, ShaderStage::Vertex);
  }

  auto samplerVarying = varyingHandler->addVarying("textureCoords", SLType::Float2);
  emitTransforms(args, vertBuilder, varyingHandler, ShaderVar(position));

  Varying coverageVar = {};
  if (aa == AAType::Coverage) {
    coverageVar = varyingHandler->addVarying("Coverage", SLType::Float);
  }

  ValueID colorUniformValue = INVALID_VALUE_ID;
  Varying colorVar = {};
  if (commonColor.has_value()) {
    colorUniformValue = FragmentUniform(args.irBuilder, COLOR, SLType::Float4);
  } else {
    colorVar = varyingHandler->addVarying(COLOR, SLType::Float4);
  }
  auto textureView = textureProxy->getTextureView();
  DEBUG_ASSERT(textureView != nullptr);
  DEBUG_ASSERT(textureView->getTexture() != nullptr);
  auto samplerHandle = programBuilder->makeSampler(textureView->getTexture(), "TextureSampler");
  // The atlas is a mask, so the read carries its sampler's own channel swizzle.
  const int readSwizzle =
      ShaderBuilder::ReadSwizzleCode(programBuilder->samplerSwizzle(samplerHandle));

  // The IR route: the atlas coordinate multiply, the texture read and the two text operators as
  // SSA values. The finalize step pulls the operator function sources the IR references.
  if (readSwizzle >= 0) {
    auto ir = args.irBuilder;
    // atlasCoord = maskCoord * atlasSize (the varying the texture read samples through).
    const auto atlasValue = atlasUniform;
    const auto* maskCoordEntry = ir->FindValue(maskCoord.name());
    if (maskCoordEntry == nullptr) {
      ir->MarkFailed("the atlas text mask coordinate has no attribute value");
      return;
    }
    const auto maskCoordValue = maskCoordEntry->id;
    const auto atlasCoord = Mul(ir, maskCoordValue, atlasValue);
    const auto textureCoordsVarying =
        ir->AddVarying({samplerVarying.name(), SLType::Float2, Precision::High, 0, false});
    ir->StoreVarying({textureCoordsVarying, ""}, atlasCoord);
    if (aa == AAType::Coverage) {
      emitVaryingIR(args, coverageVar, ShaderVar(coverage));
    }
    if (!commonColor.has_value()) {
      emitVaryingIR(args, colorVar, ShaderVar(color));
    }
    emitPositionIR(args, ShaderVar(position));
    ir->SetStage(ShaderStage::Fragment);
    if (commonColor.has_value()) {
      const auto colorValue = colorUniformValue;
      const auto colorOutput = args.colorOutput;
      ir->StoreOutput(colorOutput, colorValue);
    } else {
      const auto colorValue = colorVar.value();
      const auto colorOutput = args.colorOutput;
      ir->StoreOutput(colorOutput, colorValue);
    }
    const auto samplerVariableName = programBuilder->samplerVariable(samplerHandle).name();
    const auto* samplerEntry = ir->FindValue(samplerVariableName);
    const auto samplerValue = samplerEntry != nullptr ? samplerEntry->id : INVALID_VALUE_ID;
    if (samplerValue != INVALID_VALUE_ID) {
      const auto textureCoordsIn = samplerVarying.value();
      const auto textTexel =
          ir->CreateTextureSample(samplerValue, textureCoordsIn, "textTexel", readSwizzle);
      const auto textCoverage =
          TextCoverageFromAlphaOp::Emit(ir, Value<Float4>::Make(ir, textTexel)).id();
      const auto coverageOutput = args.coverageOutput;
      ir->StoreOutput(coverageOutput, textCoverage);
      if (!textureView->isAlphaOnly()) {
        const auto textColor =
            TextColorUnpremulOp::Emit(ir, Value<Float4>::Make(ir, textTexel)).id();
        const auto colorOutput = args.colorOutput;
        ir->StoreOutput(colorOutput, textColor);
      }
    }
  }
}

void GLSLAtlasTextGeometryProcessor::setData(UniformData* vertexUniformData,
                                             UniformData* fragmentUniformData,
                                             FPCoordTransformIter* transformIter) const {
  auto atlasSizeInv = textureProxy->getTextureView()->getTextureCoord(1.f, 1.f);
  vertexUniformData->setData(ATLAS_SIZE_INV, std::array<float, 2>{atlasSizeInv.x, atlasSizeInv.y});
  setTransformDataHelper(Matrix::I(), vertexUniformData, transformIter);
  if (commonColor.has_value()) {
    fragmentUniformData->setData(
        COLOR, std::array<float, 4>{commonColor->red, commonColor->green, commonColor->blue,
                                      commonColor->alpha});
  }
}
}  // namespace tgfx
