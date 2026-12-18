/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <memory>
#include "core/shaders/PerlinNoiseShader.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {
class Context;
class Texture;
class TextureView;

// The procedural-noise source processor: an ordinary leaf of the fragment chain. Its parameters are
// its own uniforms and its two lookup tables its own samplers, and emitCode emits the noise operator
// the requested form needs. The dedicated perlin kernel and its folded slot records were removed
// with the chain graph.
class PerlinNoiseFragmentProcessor : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  static PlacementPtr<PerlinNoiseFragmentProcessor> Make(
      BlockAllocator* allocator, Context* context, PerlinNoiseType noiseType, int numOctaves,
      bool stitchTiles, std::unique_ptr<PerlinNoiseShader::PaintingData> paintingData,
      const Matrix* uvMatrix);

  std::string name() const override {
    return "PerlinNoiseFragmentProcessor";
  }

  PerlinNoiseType getNoiseType() const {
    return noiseType;
  }

  int getNumOctaves() const {
    return numOctaves;
  }

  bool isStitchTiles() const {
    return stitchTiles;
  }

  const PerlinNoiseShader::PaintingData* getPaintingData() const {
    return paintingData.get();
  }

  /// The sampler slot order onTextureAt serves; emitCode indexes the same constants.
  enum SamplerSlot : size_t { PERM_SLOT = 0, NOISE_SLOT = 1 };

  size_t onCountTextureSamplers() const override {
    return 2;
  }

  std::shared_ptr<Texture> onTextureAt(size_t index) const override;

  SamplerState onSamplerStateAt(size_t index) const override;

 protected:
  PerlinNoiseFragmentProcessor(PerlinNoiseType noiseType, int numOctaves, bool stitchTiles,
                               std::unique_ptr<PerlinNoiseShader::PaintingData> paintingData,
                               std::shared_ptr<TextureView> permutationsView,
                               std::shared_ptr<TextureView> noiseView, const Matrix* uvMatrix);

  PerlinNoiseType noiseType;
  int numOctaves;
  bool stitchTiles;
  std::unique_ptr<PerlinNoiseShader::PaintingData> paintingData;
  std::shared_ptr<TextureView> permutationsView;
  std::shared_ptr<TextureView> noiseView;
  CoordTransform coordTransform;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float2, baseFrequency),
                      (Float2, stitchData))
  // clang-format on
};
}  // namespace tgfx
