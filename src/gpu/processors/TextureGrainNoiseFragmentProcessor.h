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

#pragma once

#include "core/filters/TextureImageFilter.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/resources/TextureView.h"

namespace tgfx {

class Context;

/**
 * Emits the compatibility grain noise field as a standalone child processor. The parent texture
 * processor only consumes the resulting signed R/G displacement channels.
 */
class TextureGrainNoiseFragmentProcessor : public FragmentProcessor {
 public:
  static PlacementPtr<TextureGrainNoiseFragmentProcessor> Make(BlockAllocator* allocator,
                                                               Context* context,
                                                               const TextureGrainParams& params,
                                                               const Matrix& coordMatrix);

  std::string name() const override {
    return "TextureGrainNoiseFragmentProcessor";
  }

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

  size_t onCountTextureSamplers() const override;

  std::shared_ptr<Texture> onTextureAt(size_t index) const override;

  SamplerState onSamplerStateAt(size_t index) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  friend class BlockAllocator;

  TextureGrainNoiseFragmentProcessor(std::shared_ptr<TextureView> gradientView,
                                     const TextureGrainParams& params, const Matrix& coordMatrix);

  std::shared_ptr<TextureView> gradientView;
  TextureGrainParams params = {};
  CoordTransform coordTransform;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float4, Common),
                      (Float2, CenterInSource),
                      (Float1, SourcePixelsPerLayerUnit),
                      (Float4, Offsets01),
                      (Float4, Offsets2))
  // clang-format on
};

}  // namespace tgfx
