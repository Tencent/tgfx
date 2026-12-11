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

#include "gpu/processors/PerlinNoiseFragmentProcessor.h"
#include <algorithm>
#include <cstring>
#include "GeneratedOps.gen.h"
#include "core/shaders/PerlinNoiseShader.h"
#include "gpu/resources/TextureView.h"

namespace tgfx {

PerlinNoiseFragmentProcessor::PerlinNoiseFragmentProcessor(
    PerlinNoiseType noiseType, int numOctaves, bool stitchTiles,
    std::unique_ptr<PerlinNoiseShader::PaintingData> paintingData,
    std::shared_ptr<TextureView> permutationsView, std::shared_ptr<TextureView> noiseView,
    const Matrix* uvMatrix)
    : FragmentProcessor(ClassID()), noiseType(noiseType), numOctaves(numOctaves),
      stitchTiles(stitchTiles), paintingData(std::move(paintingData)),
      permutationsView(std::move(permutationsView)), noiseView(std::move(noiseView)) {
  if (uvMatrix) {
    coordTransform = CoordTransform(*uvMatrix);
  }
  addCoordTransform(&coordTransform);
}

std::shared_ptr<Texture> PerlinNoiseFragmentProcessor::onTextureAt(size_t index) const {
  if (index == kPermSlot) {
    return permutationsView->getTexture();
  }
  return noiseView->getTexture();
}

SamplerState PerlinNoiseFragmentProcessor::onSamplerStateAt(size_t) const {
  return SamplerState(SamplingOptions(FilterMode::Nearest));
}

void PerlinNoiseFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t key = static_cast<uint32_t>(numOctaves);
  key = key << 3;
  if (noiseType == PerlinNoiseType::FractalNoise) {
    key |= 0x1;
  } else {
    key |= 0x2;
  }
  if (stitchTiles) {
    key |= 0x4;
  }
  bytesKey->write(key);
}

PlacementPtr<PerlinNoiseFragmentProcessor> PerlinNoiseFragmentProcessor::MakeFromViews(
    BlockAllocator* allocator, PerlinNoiseType noiseType, int numOctaves, bool stitchTiles,
    std::unique_ptr<PerlinNoiseShader::PaintingData> paintingData,
    std::shared_ptr<TextureView> permutationsView, std::shared_ptr<TextureView> noiseView,
    const Matrix* uvMatrix) {
  if (paintingData == nullptr || permutationsView == nullptr || noiseView == nullptr) {
    return nullptr;
  }
  return allocator->make<PerlinNoiseFragmentProcessor>(
      noiseType, numOctaves, stitchTiles, std::move(paintingData), std::move(permutationsView),
      std::move(noiseView), uvMatrix);
}

PlacementPtr<PerlinNoiseFragmentProcessor> PerlinNoiseFragmentProcessor::Make(
    BlockAllocator* allocator, Context* context, PerlinNoiseType noiseType, int numOctaves,
    bool stitchTiles, std::unique_ptr<PerlinNoiseShader::PaintingData> paintingData,
    const Matrix* uvMatrix) {
  if (paintingData == nullptr) {
    return nullptr;
  }

  // Upload permutations texture: 256x1 A8.
  auto permutationsView = TextureView::MakeAlpha(
      context, PerlinNoiseShader::BLOCK_SIZE, 1, paintingData->latticeSelector,
      static_cast<size_t>(PerlinNoiseShader::BLOCK_SIZE), false);
  if (permutationsView == nullptr) {
    return nullptr;
  }

  // Upload noise texture: 256x4 RGBA8888.
  // noise[4][256][2] is uint16_t array. Each row is one channel (R/G/B/A of the output noise).
  // Each uint16_t pair [gradX, gradY] maps to one RGBA pixel:
  //   R = low8(gradX), G = high8(gradX), B = low8(gradY), A = high8(gradY)
  auto noiseView =
      TextureView::MakeRGBA(context, PerlinNoiseShader::BLOCK_SIZE, 4,
                            reinterpret_cast<const uint8_t*>(&paintingData->noise[0][0][0]),
                            static_cast<size_t>(PerlinNoiseShader::BLOCK_SIZE) * 4, false);
  if (noiseView == nullptr) {
    return nullptr;
  }

  return allocator->make<PerlinNoiseFragmentProcessor>(
      noiseType, numOctaves, stitchTiles, std::move(paintingData), std::move(permutationsView),
      std::move(noiseView), uvMatrix);
}

Value<Float4> PerlinNoiseFragmentProcessor::emitCode(ShaderCtx& ctx) const {
  auto p = FParameters::declare(ctx);
  const auto permSampler = ctx.sampler<Texture2D>(kPermSlot);
  const auto noiseSampler = ctx.sampler<Texture2D>(kNoiseSlot);
  const auto coord = ctx.perspCoord(0);
  // The text route appends the stitch math and the turbulence abs() only for the forms that need
  // them, so each combination is its own operator and an unstitched form never reads the stitch
  // data.
  const bool fractal = noiseType == PerlinNoiseType::FractalNoise;
  if (stitchTiles) {
    return fractal ? PerlinNoiseFractalStitchOp::Emit(ctx, permSampler, noiseSampler, coord,
                                                      p.baseFrequency, p.stitchData, numOctaves)
                   : PerlinNoiseTurbulenceStitchOp::Emit(ctx, permSampler, noiseSampler, coord,
                                                         p.baseFrequency, p.stitchData, numOctaves);
  }
  return fractal ? PerlinNoiseFractalOp::Emit(ctx, permSampler, noiseSampler, coord,
                                              p.baseFrequency, numOctaves)
                 : PerlinNoiseTurbulenceOp::Emit(ctx, permSampler, noiseSampler, coord,
                                                 p.baseFrequency, numOctaves);
}

void PerlinNoiseFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                             UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.baseFrequency = {paintingData->baseFrequencyX, paintingData->baseFrequencyY};
  // The kernel always reads the member, and the uniform buffer is pooled and reused, so a skipped
  // write would expose the previous draw's bytes. Zero is the no-stitching value the shader's step
  // term expects.
  p.stitchData = stitchTiles ? std::array<float, 2>{static_cast<float>(paintingData->stitchWidth),
                                                    static_cast<float>(paintingData->stitchHeight)}
                             : std::array<float, 2>{0.0f, 0.0f};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
