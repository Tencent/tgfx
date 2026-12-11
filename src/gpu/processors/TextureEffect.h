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

#pragma once

#include "gpu/SamplerState.h"
#include "gpu/SamplingArgs.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/proxies/TextureProxy.h"
#include "gpu/resources/YUVTextureView.h"

namespace tgfx {
class TextureEffect : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  void onComputeProcessorKey(BytesKey* bytesKey) const override;
  static PlacementPtr<FragmentProcessor> Make(BlockAllocator* allocator,
                                              std::shared_ptr<TextureProxy> proxy,
                                              const SamplingArgs& args = {},
                                              const Matrix* uvMatrix = nullptr,
                                              bool forceAsMask = false);

  static PlacementPtr<FragmentProcessor> MakeRGBAAA(BlockAllocator* allocator,
                                                    std::shared_ptr<TextureProxy> proxy,
                                                    const SamplingArgs& args,
                                                    const Point& alphaStart,
                                                    const Matrix* uvMatrix = nullptr);

  std::string name() const override {
    return "TextureEffect";
  }

  bool isYUV() const;

  bool isAlphaOnly() const;

  bool hasRGBAAA() const {
    return alphaStart != Point::Zero();
  }

  bool needSubset() const;

  bool isStrict() const {
    return constraint == SrcRectConstraint::Strict;
  }

  // True when the coordinate transform carries a projective matrix. The plain precompiled texture
  // templates transform coordinates affinely (no w division), so matchers use this to keep a
  // projective source off them; the runtime route emits a perspective-divided coordinate.
  /// The leaf's coordinate transform (the mask sampling rides on it).
  const CoordTransform& getCoordTransform() const {
    return coordTransform;
  }

  bool hasPerspective() const {
    return coordTransform.matrix.hasPerspective();
  }

  /** The YUV planes behind this texture, or null for a single-plane texture. */
  YUVTextureView* getYUVTexture() const;

  /** The texture proxy this effect samples; the IR-driven bind matches its leaf by it. */
  std::shared_ptr<TextureProxy> getTextureProxy() const {
    return textureProxy;
  }

 protected:
  TextureEffect(std::shared_ptr<TextureProxy> proxy, const SamplerState& samplerState,
                SrcRectConstraint constraint, const Point& alphaStart, const Matrix& uvMatrix,
                const std::optional<Rect>& subset);

  TextureEffect(std::shared_ptr<TextureProxy> proxy, const SamplingOptions& sampling,
                SrcRectConstraint constraint, const Point& alphaStart, const Matrix& uvMatrix,
                const std::optional<Rect>& subset)
      : TextureEffect(proxy, SamplerState(sampling), constraint, alphaStart, uvMatrix, subset) {
  }

  size_t onCountTextureSamplers() const override;

  std::shared_ptr<Texture> onTextureAt(size_t index) const override;
  SamplerState onSamplerStateAt(size_t) const override {
    return samplerState;
  }

  TextureView* getTextureView() const;

  std::shared_ptr<TextureProxy> textureProxy;
  SamplerState samplerState;
  SrcRectConstraint constraint = SrcRectConstraint::Fast;
  Point alphaStart = {};
  CoordTransform coordTransform;
  std::optional<Rect> subset = std::nullopt;

 private:
  Value<Float4> emitDefaultTextureCode(ShaderCtx& ctx) const;
  Value<Float4> emitYUVTextureCode(ShaderCtx& ctx) const;
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// One table per condition: a group is declared and uploaded only while its condition holds.
  /// The field name is the uniform name the IR registers, and the list order is the std140 layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FSubsetParameters,
                      (Float4, Subset))
  TGFX_UNIFORM_STRUCT(FAlphaStartParameters,
                      (Float2, AlphaStart))
  TGFX_UNIFORM_STRUCT(FYUVConversionParameters,
                      (Float3x3, Mat3ColorConversion))
  // clang-format on
};
}  // namespace tgfx
