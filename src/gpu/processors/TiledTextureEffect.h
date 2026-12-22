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

#include <optional>
#include "gpu/SamplerState.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/proxies/TextureProxy.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Rect.h"
#include "tgfx/gpu/ImageOrigin.h"

namespace tgfx {

class TiledTextureEffect : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  void onComputeProcessorKey(BytesKey* bytesKey) const override;
  static PlacementPtr<FragmentProcessor> Make(BlockAllocator* allocator,
                                              std::shared_ptr<TextureProxy> textureProxy,
                                              const SamplingArgs& args,
                                              const Matrix* uvMatrix = nullptr,
                                              bool forceAsMask = false);

  std::string name() const override {
    return "TiledTextureEffect";
  }

  enum class ShaderMode {
    None,
    Clamp,
    RepeatNearestNone,
    RepeatLinearNone,
    RepeatLinearMipmap,
    RepeatNearestMipmap,
    MirrorRepeat,
    ClampToBorderNearest,
    ClampToBorderLinear,
  };

  struct Axis {
    enum class Transform { PassThrough, Repeat, RepeatMipmap, Mirror };
    enum class Edge { None, Clamp, RepeatLinear, BorderNearest, BorderLinear };
    Transform transform;
    Edge edge;

    static Axis Make(ShaderMode mode);
    bool mipmapSeam() const {
      return transform == Transform::RepeatMipmap;
    }
    bool needsSubset() const {
      return transform != Transform::PassThrough || edge == Edge::BorderNearest;
    }
    bool needsClamp() const {
      return edge != Edge::None && edge != Edge::BorderNearest;
    }
    bool pixelCoords() const {
      return mipmapSeam() || edge == Edge::RepeatLinear || edge == Edge::BorderNearest ||
             edge == Edge::BorderLinear;
    }
  };

  struct ShaderPlan {
    Axis x;
    Axis y;
    bool dimension;
    ShaderPlan(ShaderMode modeX, ShaderMode modeY, TextureType type)
        : x(Axis::Make(modeX)), y(Axis::Make(modeY)),
          dimension(type != TextureType::Rectangle && (x.pixelCoords() || y.pixelCoords())) {
    }
    bool subset() const {
      return x.needsSubset() || y.needsSubset();
    }
    bool clamp() const {
      return x.needsClamp() || y.needsClamp();
    }
  };

  // The texture facts the sampling resolution depends on. They come from the texture view once
  // it exists, or from the proxy of a pending single-plane upload, whose view is created from
  // exactly these facts before any draw of the same flush executes.
  struct SamplingSource {
    int width = 0;
    int height = 0;
    TextureType type = TextureType::TwoD;
    bool hasMipmaps = false;
    ImageOrigin origin = ImageOrigin::TopLeft;
    const GPUFeatures* features = nullptr;
  };

  /// The texture proxy this effect samples; the IR-driven bind matches its leaf by it.
  std::shared_ptr<TextureProxy> getTextureProxy() const {
    return textureProxy;
  }

  bool isAlphaOnly() const;

  /// The texture view the sampling references; null while the texture is not instantiated yet.
  const TextureView* getTextureView() const;

 protected:
  struct Sampling {
    Sampling(const SamplingSource& source, SamplerState sampler, const Rect& subset);

    Sampling(const TextureView* textureView, SamplerState sampler, const Rect& subset);

    ShaderPlan plan(TextureType type) const {
      return {shaderModeX, shaderModeY, type};
    }

    uint32_t shaderKey(SrcRectConstraint constraint) const {
      auto flags = static_cast<uint32_t>(shaderModeX);
      flags |= static_cast<uint32_t>(shaderModeY) << 4;
      if (constraint == SrcRectConstraint::Strict) flags |= 1u << 8;
      return flags;
    }

    SamplerState hardwareSampler;
    ShaderMode shaderModeX = ShaderMode::None;
    ShaderMode shaderModeY = ShaderMode::None;
    Rect shaderSubset = {};
    Rect shaderClamp = {};
  };

  TiledTextureEffect(std::shared_ptr<TextureProxy> proxy, const SamplerState& samplerState,
                     SrcRectConstraint constraint, const Matrix& uvMatrix,
                     const std::optional<Rect>& subset);

  size_t onCountTextureSamplers() const override;

  std::shared_ptr<Texture> onTextureAt(size_t) const override;

  SamplerState onSamplerStateAt(size_t) const override;

  // The sampling source for the texture view, or for a pending single-plane upload when the view
  // does not exist yet. Returns false when neither is available.
  bool getSamplingSource(SamplingSource* source) const;

  static ShaderMode GetShaderMode(TileMode tileMode, FilterMode filter, MipmapMode mipmapMode);

  std::shared_ptr<TextureProxy> textureProxy;
  SamplerState samplerState;
  CoordTransform coordTransform;
  Rect subset = Rect::MakeEmpty();
  SrcRectConstraint constraint = SrcRectConstraint::Fast;

 public:
  Value<Float4> emitCode(ShaderCtx& ctx) const override;

 private:
  struct UniformIds {
    Value<Float4> subset = {};
    Value<Float4> clamp = {};
    Value<Float2> dimensions = {};
  };

  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  static UniformIds initUniform(ShaderCtx& ctx, const ShaderPlan& plan);

  /// One table per condition: a group is declared and uploaded only while its flag holds. The
  /// field name is the uniform name the IR registers, and the list order is the std140 layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FSubsetParameters,
                      (Float4, Subset))
  TGFX_UNIFORM_STRUCT(FClampParameters,
                      (Float4, Clamp))
  TGFX_UNIFORM_STRUCT(FDimensionParameters,
                      (Float2, Dimension))
  // clang-format on
};
}  // namespace tgfx
