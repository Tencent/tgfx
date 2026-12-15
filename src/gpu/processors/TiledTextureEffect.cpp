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

#include "TiledTextureEffect.h"
#include <algorithm>
#include "ConstColorProcessor.h"
#include "GeneratedOps.gen.h"
#include "TextureEffect.h"
#include "core/utils/MathExtra.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ProxyProvider.h"
#include "gpu/SamplerState.h"
#include "gpu/ShaderCaps.h"
#include "gpu/Swizzle.h"
#include "gpu/emit/TextureRead.h"
#include "gpu/processors/TextureEffect.h"

namespace tgfx {

TiledTextureEffect::ShaderMode TiledTextureEffect::GetShaderMode(TileMode tileMode,
                                                                 FilterMode filter,
                                                                 MipmapMode mipmapMode) {
  switch (tileMode) {
    case TileMode::Mirror:
      return ShaderMode::MirrorRepeat;
    case TileMode::Clamp:
      return ShaderMode::Clamp;
    case TileMode::Repeat:
      switch (mipmapMode) {
        case MipmapMode::None:
          switch (filter) {
            case FilterMode::Nearest:
              return ShaderMode::RepeatNearestNone;
            case FilterMode::Linear:
              return ShaderMode::RepeatLinearNone;
          }
        case MipmapMode::Nearest:
        case MipmapMode::Linear:
          switch (filter) {
            case FilterMode::Nearest:
              return ShaderMode::RepeatNearestMipmap;
            case FilterMode::Linear:
              return ShaderMode::RepeatLinearMipmap;
          }
      }
    case TileMode::Decal:
      switch (filter) {
        case FilterMode::Nearest:
          return ShaderMode::ClampToBorderNearest;
        case FilterMode::Linear:
          return ShaderMode::ClampToBorderLinear;
      }
  }
  return ShaderMode::None;
}

bool TiledTextureEffect::ShaderModeRequiresUnormCoord(ShaderMode mode) {
  switch (mode) {
    case ShaderMode::None:
    case ShaderMode::Clamp:
    case ShaderMode::RepeatNearestNone:
    case ShaderMode::MirrorRepeat:
      return false;
    case ShaderMode::RepeatLinearNone:
    case ShaderMode::RepeatNearestMipmap:
    case ShaderMode::RepeatLinearMipmap:
    case ShaderMode::ClampToBorderNearest:
    case ShaderMode::ClampToBorderLinear:
      return true;
  }
  return false;
}

TiledTextureEffect::Sampling::Sampling(const SamplingSource& source, SamplerState sampler,
                                       const Rect& subset) {
  struct Span {
    float a = 0.f;
    float b = 0.f;

    Span makeInset(float o) const {
      Span r = {a + o, b - o};
      if (r.a > r.b) {
        r.a = r.b = (r.a + r.b) / 2;
      }
      return r;
    }
  };
  struct Result1D {
    ShaderMode shaderMode = ShaderMode::None;
    Span shaderSubset;
    Span shaderClamp;
    TileMode hwMode = TileMode::Clamp;
  };
  auto canDoWrapInHW = [&](TileMode tileMode) {
    if (tileMode == TileMode::Decal && !source.features->clampToBorder) {
      return false;
    }
    if (source.type != TextureType::TwoD &&
        !(tileMode == TileMode::Clamp || tileMode == TileMode::Decal)) {
      return false;
    }
    return true;
  };
  auto resolve = [&](int size, TileMode tileMode, Span subsetSpan, float linearFilterInset) {
    Result1D r;
    // Populate shaderSubset even when the wrap is done in hardware: the shared AOT fill kernels
    // clamp every sample to the Subset uniform unconditionally, so it must hold real bounds (the
    // full texture span here) rather than the empty default. The JIT path ignores it (no Subset
    // uniform is emitted for hardware-wrapped modes).
    r.shaderSubset = subsetSpan;
    bool canDoModeInHW = canDoWrapInHW(tileMode);
    if (canDoModeInHW && subsetSpan.a <= 0 && subsetSpan.b >= static_cast<float>(size)) {
      r.hwMode = tileMode;
      return r;
    }
    if (sampler.magFilterMode == FilterMode::Nearest &&
        sampler.minFilterMode == FilterMode::Nearest) {
      Span isubset{std::floor(subsetSpan.a), std::ceil(subsetSpan.b)};
      // This inset prevents sampling neighboring texels that could occur when
      // texture coords fall exactly at texel boundaries (depending on precision
      // and GPU-specific snapping at the boundary).
      r.shaderClamp = isubset.makeInset(0.5f);
    } else {
      r.shaderClamp = subsetSpan.makeInset(linearFilterInset);
    }
    auto mipmapMode = source.hasMipmaps ? sampler.mipmapMode : MipmapMode::None;
    auto filterMode =
        sampler.minFilterMode == FilterMode::Nearest || sampler.magFilterMode == FilterMode::Nearest
            ? FilterMode::Nearest
            : FilterMode::Linear;
    r.shaderMode = GetShaderMode(tileMode, filterMode, mipmapMode);
    DEBUG_ASSERT(r.shaderMode != ShaderMode::None);
    return r;
  };

  Span subsetX{subset.left, subset.right};
  auto x = resolve(source.width, sampler.tileModeX, subsetX, 0.5f);
  Span subsetY{subset.top, subset.bottom};
  auto y = resolve(source.height, sampler.tileModeY, subsetY, 0.5f);
  hardwareSampler = SamplerState(x.hwMode, y.hwMode, sampler.minFilterMode, sampler.magFilterMode,
                                 sampler.mipmapMode);
  shaderModeX = x.shaderMode;
  shaderModeY = y.shaderMode;
  shaderSubset = {x.shaderSubset.a, y.shaderSubset.a, x.shaderSubset.b, y.shaderSubset.b};
  shaderClamp = {x.shaderClamp.a, y.shaderClamp.a, x.shaderClamp.b, y.shaderClamp.b};
}

TiledTextureEffect::TiledTextureEffect(std::shared_ptr<TextureProxy> proxy,
                                       const SamplerState& samplerState,
                                       SrcRectConstraint constraint, const Matrix& uvMatrix,
                                       const std::optional<Rect>& subset)
    : FragmentProcessor(ClassID()), textureProxy(std::move(proxy)), samplerState(samplerState),
      coordTransform(uvMatrix, textureProxy.get()),
      subset(subset.value_or(Rect::MakeWH(textureProxy->width(), textureProxy->height()))),
      constraint(constraint) {
  addCoordTransform(&coordTransform);
}

bool TiledTextureEffect::getSamplingSource(SamplingSource* source) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return false;
  }
  source->width = textureView->width();
  source->height = textureView->height();
  source->type = textureView->getTexture()->type();
  source->hasMipmaps = textureView->hasMipmaps();
  source->origin = textureView->origin();
  source->features = textureView->getContext()->gpu()->features();
  return true;
}

TiledTextureEffect::Sampling::Sampling(const TextureView* textureView, SamplerState sampler,
                                       const Rect& subset)
    : Sampling(SamplingSource{textureView->width(), textureView->height(),
                              textureView->getTexture()->type(), textureView->hasMipmaps(),
                              textureView->origin(), textureView->getContext()->gpu()->features()},
               sampler, subset) {
}

bool TiledTextureEffect::isAlphaOnly() const {
  return textureProxy->isAlphaOnly();
}

size_t TiledTextureEffect::onCountTextureSamplers() const {
  auto textureView = getTextureView();
  return textureView ? 1 : 0;
}

std::shared_ptr<Texture> TiledTextureEffect::onTextureAt(size_t) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return nullptr;
  }
  return textureView->getTexture();
}

SamplerState TiledTextureEffect::onSamplerStateAt(size_t) const {
  // Computed from the live view on every call: the view (and its mipmap state) can change after
  // the effect is built, so a snapshot taken at first use would go stale.
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return {};
  }
  SamplingSource source = {};
  if (!getSamplingSource(&source)) {
    return {};
  }
  return Sampling(source, samplerState, subset).hardwareSampler;
}

const TextureView* TiledTextureEffect::getTextureView() const {
  auto textureView = textureProxy->getTextureView().get();
  if (textureView && !textureView->isYUV()) {
    return textureView;
  }
  return nullptr;
}

void TiledTextureEffect::onComputeProcessorKey(BytesKey* bytesKey) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return;
  }
  // Sometimes textureProxy->isAlphaOnly() != texture->isAlphaOnly(), we use
  // textureProxy->isAlphaOnly() to determine the alpha-only flag.
  bytesKey->write(textureProxy->isAlphaOnly());
  Sampling sampling(textureView, samplerState, subset);
  auto flags = static_cast<uint32_t>(sampling.shaderModeX);
  flags |= static_cast<uint32_t>(sampling.shaderModeY) << 4;
  flags |= constraint == SrcRectConstraint::Strict ? static_cast<uint32_t>(1) << 8 : 0;
  bytesKey->write(flags);
}

namespace {

// The per-axis mode the shared sampler receives: 0 none/clamp/border (the coordinate passes
// through), 1 repeat, 2 repeat with the mipmap seam, 3 mirror.
int AxisModeOf(TiledTextureEffect::ShaderMode mode) {
  switch (mode) {
    case TiledTextureEffect::ShaderMode::None:
    case TiledTextureEffect::ShaderMode::Clamp:
    case TiledTextureEffect::ShaderMode::ClampToBorderNearest:
    case TiledTextureEffect::ShaderMode::ClampToBorderLinear:
      return 0;
    case TiledTextureEffect::ShaderMode::RepeatNearestNone:
    case TiledTextureEffect::ShaderMode::RepeatLinearNone:
      return 1;
    case TiledTextureEffect::ShaderMode::RepeatNearestMipmap:
    case TiledTextureEffect::ShaderMode::RepeatLinearMipmap:
      return 2;
    case TiledTextureEffect::ShaderMode::MirrorRepeat:
      return 3;
  }
  return 0;
}

// The axis mode that carries the mipmap seam and reads a second tap per axis.
constexpr int AXIS_MODE_MIPMAP_SEAM = 2;

template <size_t N>
Value<Float1> Component(Value<Float4> value, const char (&channel)[N]) {
  return value.Select<Float1>(channel);
}

// A unorm coordinate becomes a pixel coordinate once the texture dimensions are known; a read
// that never normalizes leaves its coordinate alone.
Value<Float2> ScaledByDimensions(Value<Float2> coord, Value<Float2> dimensions,
                                 bool hasDimensions) {
  if (!hasDimensions) {
    return coord;
  }
  return coord * dimensions;
}

// One tap of the tiled read. It goes through the IR sample node, which picks the 2D, rectangle or
// external reader from the sampler value's own type: no other tiled step names a sampler type.
Value<Float4> TiledTap(ShaderCtx& ctx, SamplerHandle sampler, Value<Float2> coord) {
  return ctx.sample(sampler, coord);
}

// The coordinate transform for one axis, one operator per ShaderMode. The mode is a call-site
// constant, so the shader carries only the transform it runs, and the retired text route's switch
// maps one to one onto this one.
Value<Float4> EmitAxisCoord(ShaderCtx& ctx, Value<Float1> coord, Value<Float1> lo, Value<Float1> hi,
                            TiledTextureEffect::ShaderMode mode) {
  switch (mode) {
    case TiledTextureEffect::ShaderMode::None:
    case TiledTextureEffect::ShaderMode::Clamp:
    case TiledTextureEffect::ShaderMode::ClampToBorderNearest:
    case TiledTextureEffect::ShaderMode::ClampToBorderLinear:
      return TiledAxisCoordPassThroughOp::Emit(ctx, coord);
    case TiledTextureEffect::ShaderMode::RepeatNearestNone:
    case TiledTextureEffect::ShaderMode::RepeatLinearNone:
      return TiledAxisCoordRepeatNoneOp::Emit(ctx, coord, lo, hi);
    case TiledTextureEffect::ShaderMode::RepeatNearestMipmap:
    case TiledTextureEffect::ShaderMode::RepeatLinearMipmap:
      return TiledAxisCoordRepeatMipmapOp::Emit(ctx, coord, lo, hi);
    case TiledTextureEffect::ShaderMode::MirrorRepeat:
      return TiledAxisCoordMirrorRepeatOp::Emit(ctx, coord, lo, hi);
  }
  return {};
}
/// One tiled read's per-axis state: the axis transforms, the clamped pair and the scaled pair the
/// tap reads. The clamped value is what the seam blend and the border passes compare against.
struct TiledAxisPair {
  Value<Float4> axisX = {};
  Value<Float4> axisY = {};
  Value<Float2> clamped = {};
  Value<Float2> scaled = {};
};

/// Runs both axis transforms over the input coordinate, applies the draw-level clamp and the
/// strict-subset clamp, and scales the result back to the read's coordinate space. The clamp
/// operator is emitted only for the axes whose mode uses one, so an axis that passes through keeps
/// its coordinate and never reaches the operator.
TiledAxisPair EmitTiledAxes(ShaderCtx& ctx, Value<Float2> inCoord, Value<Float4> subsetValue,
                            Value<Float4> clamp, const bool useClamp[2], Value<Float4> strictSubset,
                            Value<Float2> dimensions, bool hasDimensions,
                            TiledTextureEffect::ShaderMode modeX,
                            TiledTextureEffect::ShaderMode modeY) {
  const auto axisX = EmitAxisCoord(ctx, inCoord.x(), Component(subsetValue, "x"),
                                   Component(subsetValue, "z"), modeX);
  const auto axisY = EmitAxisCoord(ctx, inCoord.y(), Component(subsetValue, "y"),
                                   Component(subsetValue, "w"), modeY);
  auto clampedX = useClamp[0] ? TiledAxisClampOp::Emit(ctx, axisX.x(), Component(clamp, "x"),
                                                       Component(clamp, "z"))
                              : axisX.x();
  auto clampedY = useClamp[1] ? TiledAxisClampOp::Emit(ctx, axisY.x(), Component(clamp, "y"),
                                                       Component(clamp, "w"))
                              : axisY.x();
  auto clamped = ctx.construct<Float2>(clampedX, clampedY);
  if (strictSubset.valid()) {
    clamped = ClampSubsetOp::Emit(ctx, clamped, strictSubset);
  }
  return {axisX, axisY, clamped, ScaledByDimensions(clamped, dimensions, hasDimensions)};
}

/// Reads the base tap and, for an axis whose mode carries a mipmap seam, the seam-center taps and
/// their blend. An axis without a seam keeps its clamped coordinate.
Value<Float4> EmitTiledSeamBlend(ShaderCtx& ctx, SamplerHandle sampler, const TiledAxisPair& axes,
                                 Value<Float4> clamp, const bool useClamp[2],
                                 Value<Float2> dimensions, bool hasDimensions, int modeX,
                                 int modeY) {
  // The mipmap seam (axis mode 2) reads a second tap at the seam center, clamped like the primary
  // one.
  auto extraX = axes.axisX.y();
  if (modeX == AXIS_MODE_MIPMAP_SEAM && useClamp[0]) {
    extraX = TiledAxisClampOp::Emit(ctx, extraX, Component(clamp, "x"), Component(clamp, "z"));
  }
  auto extraY = axes.axisY.y();
  if (modeY == AXIS_MODE_MIPMAP_SEAM && useClamp[1]) {
    extraY = TiledAxisClampOp::Emit(ctx, extraY, Component(clamp, "y"), Component(clamp, "w"));
  }
  const auto weightX = axes.axisX.z();
  const auto weightY = axes.axisY.z();
  const auto base = TiledTap(ctx, sampler, axes.scaled);
  auto color = base;
  const auto clampedXValue = axes.clamped.x();
  const auto clampedYValue = axes.clamped.y();
  if (modeX == AXIS_MODE_MIPMAP_SEAM && modeY == AXIS_MODE_MIPMAP_SEAM) {
    const auto tapX =
        ScaledByDimensions(ctx.construct<Float2>(extraX, clampedYValue), dimensions, hasDimensions);
    const auto tapY =
        ScaledByDimensions(ctx.construct<Float2>(clampedXValue, extraY), dimensions, hasDimensions);
    const auto tapXY =
        ScaledByDimensions(ctx.construct<Float2>(extraX, extraY), dimensions, hasDimensions);
    color =
        TiledBlend4Op::Emit(ctx, base, TiledTap(ctx, sampler, tapX), TiledTap(ctx, sampler, tapY),
                            TiledTap(ctx, sampler, tapXY), weightX, weightY);
  } else if (modeX == AXIS_MODE_MIPMAP_SEAM) {
    const auto tapX =
        ScaledByDimensions(ctx.construct<Float2>(extraX, clampedYValue), dimensions, hasDimensions);
    color = TiledBlend2Op::Emit(ctx, base, TiledTap(ctx, sampler, tapX), weightX);
  } else if (modeY == AXIS_MODE_MIPMAP_SEAM) {
    const auto tapY =
        ScaledByDimensions(ctx.construct<Float2>(clampedXValue, extraY), dimensions, hasDimensions);
    color = TiledBlend2Op::Emit(ctx, base, TiledTap(ctx, sampler, tapY), weightY);
  }
  return color;
}

/// The repeat seam blend and the two border passes on top of the seam-blended color. The seam
/// blend and the linear border read the clamp overshoot; the border passes read the unclamped
/// coordinate and the subset handle.
Value<Float4> EmitTiledSeamAndBorder(ShaderCtx& ctx, SamplerHandle sampler, Value<Float4> color,
                                     const TiledAxisPair& axes, Value<Float4> clamp,
                                     Value<Float2> dimensions, bool hasDimensions, bool repeatX,
                                     bool repeatY, bool borderLinearX, bool borderLinearY,
                                     bool borderNearestX, bool borderNearestY,
                                     Value<Float2> inCoord, Value<Float4> subsetValue) {
  const auto clampedXValue = axes.clamped.x();
  const auto clampedYValue = axes.clamped.y();
  // The seam blend and the linear border read the clamp overshoot.
  const auto errX = ctx.namedLocal<Float1>("errX", axes.axisX.x() - clampedXValue).handle();
  const auto errY = ctx.namedLocal<Float1>("errY", axes.axisY.x() - clampedYValue).handle();
  // The seam blend samples on a runtime condition where the backend allows it: the overshoot
  // the clamp threw away decides whether the neighbouring texel is fetched at all. A backend
  // that needs uniform control flow fetches ahead of the branch instead, so only the mix is
  // conditional there. Every fetch goes through the IR sample node, which reads a 2D, a
  // rectangle or an external texture from the sampler value's own type, so the blend names no
  // sampler type and one body serves them all. The locals carry the text route's names, so the
  // shader reads the same.
  if (repeatX || repeatY) {
    const auto zero = ctx.constant(0.0f);
    const auto repeatCoordX =
        repeatX ? ctx.namedLocal<Float1>("repeatCoordX",
                                         TiledRepeatCoordOp::Emit(ctx, errX, Component(clamp, "x"),
                                                                  Component(clamp, "z")))
                      .handle()
                : zero;
    const auto repeatCoordY =
        repeatY ? ctx.namedLocal<Float1>("repeatCoordY",
                                         TiledRepeatCoordOp::Emit(ctx, errY, Component(clamp, "y"),
                                                                  Component(clamp, "w")))
                      .handle()
                : zero;
    // A tap lands in a local of its own name, so the shader declares it on the read.
    const auto readAt = [&](const char* name, Value<Float1> x, Value<Float1> y) {
      const auto coord = ScaledByDimensions(ctx.construct<Float2>(x, y), dimensions, hasDimensions);
      return ctx.sample(sampler, coord, name);
    };
    if (repeatX && repeatY) {
      color = TiledRepeatBlendBothOp::Emit(
          ctx, color, readAt("repeatReadX", repeatCoordX, clampedYValue),
          readAt("repeatReadY", clampedXValue, repeatCoordY),
          readAt("repeatReadXY", repeatCoordX, repeatCoordY), errX, errY);
    } else {
      // One axis wraps. The branch writes the color and the steps after it read it, so the
      // color lives in a local that spans the branch.
      const bool alongX = repeatX;
      const auto err = alongX ? errX : errY;
      const auto readX = alongX ? repeatCoordX : clampedXValue;
      const auto readY = alongX ? clampedYValue : repeatCoordY;
      const auto readName = alongX ? "repeatReadX" : "repeatReadY";
      auto textureColor = ctx.namedLocal<Float4>("textureColor", color);
      if (ctx.requiresUniformControlFlow()) {
        const auto read = readAt(readName, readX, readY);
        ctx.ifBegin(NotEqual(err, zero), [&] {
          textureColor.assign(TiledBlend2Op::Emit(ctx, textureColor.handle(), read, err));
        });
      } else {
        ctx.ifBegin(NotEqual(err, zero), [&] {
          textureColor.assign(
              TiledBlend2Op::Emit(ctx, textureColor.handle(), readAt(readName, readX, readY), err));
        });
      }
      color = textureColor.handle();
    }
  }
  if (borderLinearX && borderLinearY) {
    color = TiledBorderLinearBothOp::Emit(ctx, color, errX, errY);
  } else if (borderLinearX) {
    color = TiledBorderLinearXOp::Emit(ctx, color, errX);
  } else if (borderLinearY) {
    color = TiledBorderLinearYOp::Emit(ctx, color, errY);
  }
  if (borderNearestX && borderNearestY) {
    color = TiledBorderNearestBothOp::Emit(ctx, color, inCoord, subsetValue);
  } else if (borderNearestX) {
    color = TiledBorderNearestXOp::Emit(ctx, color, inCoord, subsetValue);
  } else if (borderNearestY) {
    color = TiledBorderNearestYOp::Emit(ctx, color, inCoord, subsetValue);
  }
  return color;
}

}  // namespace

PlacementPtr<FragmentProcessor> TiledTextureEffect::Make(BlockAllocator* allocator,
                                                         std::shared_ptr<TextureProxy> proxy,
                                                         const SamplingArgs& args,
                                                         const Matrix* uvMatrix, bool forceAsMask) {
  if (proxy == nullptr) {
    return nullptr;
  }
  if (args.tileModeX == TileMode::Clamp && args.tileModeY == TileMode::Clamp) {
    return TextureEffect::Make(allocator, std::move(proxy), args, uvMatrix, forceAsMask);
  }
  auto matrix = uvMatrix ? *uvMatrix : Matrix::I();
  SamplerState samplerState(args.tileModeX, args.tileModeY, args.sampling);
  auto isAlphaOnly = proxy->isAlphaOnly();
  PlacementPtr<FragmentProcessor> processor = allocator->make<TiledTextureEffect>(
      std::move(proxy), samplerState, args.constraint, matrix, args.sampleArea);
  if (forceAsMask && !isAlphaOnly) {
    processor = FragmentProcessor::MulInputByChildAlpha(allocator, std::move(processor));
  }
  return processor;
}

bool TiledTextureEffect::ShaderModeUsesSubset(TiledTextureEffect::ShaderMode m) {
  switch (m) {
    case TiledTextureEffect::ShaderMode::None:
    case TiledTextureEffect::ShaderMode::Clamp:
    case TiledTextureEffect::ShaderMode::ClampToBorderLinear:
      return false;
    case TiledTextureEffect::ShaderMode::RepeatNearestNone:
    case TiledTextureEffect::ShaderMode::RepeatLinearNone:
    case TiledTextureEffect::ShaderMode::RepeatNearestMipmap:
    case TiledTextureEffect::ShaderMode::RepeatLinearMipmap:
    case TiledTextureEffect::ShaderMode::MirrorRepeat:
    case TiledTextureEffect::ShaderMode::ClampToBorderNearest:
      return true;
  }
  return false;
}

bool TiledTextureEffect::ShaderModeUsesClamp(TiledTextureEffect::ShaderMode m) {
  switch (m) {
    case TiledTextureEffect::ShaderMode::None:
    case TiledTextureEffect::ShaderMode::ClampToBorderNearest:
      return false;
    case TiledTextureEffect::ShaderMode::Clamp:
    case TiledTextureEffect::ShaderMode::RepeatNearestNone:
    case TiledTextureEffect::ShaderMode::RepeatLinearNone:
    case TiledTextureEffect::ShaderMode::RepeatNearestMipmap:
    case TiledTextureEffect::ShaderMode::RepeatLinearMipmap:
    case TiledTextureEffect::ShaderMode::MirrorRepeat:
    case TiledTextureEffect::ShaderMode::ClampToBorderLinear:
      return true;
  }
  return false;
}

TiledTextureEffect::UniformIds TiledTextureEffect::initUniform(ShaderCtx& ctx,
                                                               const TextureView* textureView,
                                                               const Sampling& sampling,
                                                               const bool useClamp[2]) const {
  const auto flags = uniformFlags(sampling, textureView, useClamp);
  UniformIds ids = {};
  if (flags.subset) {
    ids.subset = FSubsetParameters::declare(ctx).Subset;
  }
  if (flags.clamp) {
    ids.clamp = FClampParameters::declare(ctx).Clamp;
  }
  if (flags.dimension) {
    ids.dimensions = FDimensionParameters::declare(ctx).Dimension;
  }
  return ids;
}

TiledTextureEffect::UniformFlags TiledTextureEffect::uniformFlags(const Sampling& sampling,
                                                                  const TextureView* textureView,
                                                                  const bool useClamp[2]) const {
  UniformFlags flags = {};
  flags.subset =
      ShaderModeUsesSubset(sampling.shaderModeX) || ShaderModeUsesSubset(sampling.shaderModeY);
  flags.clamp = useClamp[0] || useClamp[1];
  flags.dimension = (ShaderModeRequiresUnormCoord(sampling.shaderModeX) ||
                     ShaderModeRequiresUnormCoord(sampling.shaderModeY)) &&
                    textureView->getTexture()->type() != TextureType::Rectangle;
  return flags;
}

namespace {

/// Returns one rect uniform (the subset or the clamp) in the texture's coordinate space. The
/// bottom-left origin flip and the unorm normalization both depend on the view, so the view and
/// the dimension-uniform flag travel as parameters instead of captures.
std::array<float, 4> SubsetRect(const TextureView* textureView, bool hasDimensionUniform,
                                Rect subset) {
  float rect[4] = {subset.left, subset.top, subset.right, subset.bottom};
  if (textureView->origin() == ImageOrigin::BottomLeft) {
    auto h = static_cast<float>(textureView->height());
    rect[1] = h - rect[1];
    rect[3] = h - rect[3];
    std::swap(rect[1], rect[3]);
  }
  auto type = textureView->getTexture()->type();
  if (!hasDimensionUniform && type != TextureType::Rectangle) {
    auto lt =
        textureView->getTextureCoord(static_cast<float>(rect[0]), static_cast<float>(rect[1]));
    auto rb =
        textureView->getTextureCoord(static_cast<float>(rect[2]), static_cast<float>(rect[3]));
    rect[0] = lt.x;
    rect[1] = lt.y;
    rect[2] = rb.x;
    rect[3] = rb.y;
  }
  return {rect[0], rect[1], rect[2], rect[3]};
}

}  // namespace

void TiledTextureEffect::onSetData(UniformData* /*vertexUniformData*/,
                                   UniformData* fragmentUniformData) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return;
  }
  Sampling sampling(textureView, samplerState, subset);
  const bool useClamp[2] = {ShaderModeUsesClamp(sampling.shaderModeX),
                            ShaderModeUsesClamp(sampling.shaderModeY)};
  const auto flags = uniformFlags(sampling, textureView, useClamp);
  if (flags.dimension) {
    auto dimensions = textureView->getTextureCoord(1.f, 1.f);
    FDimensionParameters dimensionParams = {};
    dimensionParams.Dimension = {dimensions.x, dimensions.y};
    dimensionParams.upload(fragmentUniformData);
  }
  if (flags.subset) {
    FSubsetParameters subsetParams = {};
    subsetParams.Subset = SubsetRect(textureView, flags.dimension, sampling.shaderSubset);
    subsetParams.upload(fragmentUniformData);
  }
  if (flags.clamp) {
    FClampParameters clampParams = {};
    clampParams.Clamp = SubsetRect(textureView, flags.dimension, sampling.shaderClamp);
    clampParams.upload(fragmentUniformData);
  }
}

Value<Float4> TiledTextureEffect::emitCode(ShaderCtx& ctx) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    // The view is not ready: the read contributes nothing, but the stage still owes its output a
    // value, or the next link reads a local no statement writes.
    return ctx.zero();
  }
  const auto texCoord = ctx.textureCoord(0);
  Sampling sampling(textureView, samplerState, subset);
  const auto sampler = ctx.samplerHandle(0);
  Value<Float4> textureValue = {};
  if (sampling.shaderModeX == TiledTextureEffect::ShaderMode::None &&
      sampling.shaderModeY == TiledTextureEffect::ShaderMode::None) {
    if (ctx.hasSampler(sampler)) {
      textureValue = ctx.sample(sampler, texCoord);
    }
  } else {
    bool useClamp[2] = {ShaderModeUsesClamp(sampling.shaderModeX),
                        ShaderModeUsesClamp(sampling.shaderModeY)};
    const auto ids = initUniform(ctx, textureView, sampling, useClamp);
    const int modeX = AxisModeOf(sampling.shaderModeX);
    const int modeY = AxisModeOf(sampling.shaderModeY);
    // The linear repeat modes need the seam blend whether or not they also carry a mipmap seam,
    // so this pair is judged on the original mode, not on the axis-mode encoding above.
    const bool repeatX = sampling.shaderModeX == TiledTextureEffect::ShaderMode::RepeatLinearNone ||
                         sampling.shaderModeX == TiledTextureEffect::ShaderMode::RepeatLinearMipmap;
    const bool repeatY = sampling.shaderModeY == TiledTextureEffect::ShaderMode::RepeatLinearNone ||
                         sampling.shaderModeY == TiledTextureEffect::ShaderMode::RepeatLinearMipmap;
    const bool borderLinearX =
        sampling.shaderModeX == TiledTextureEffect::ShaderMode::ClampToBorderLinear;
    const bool borderLinearY =
        sampling.shaderModeY == TiledTextureEffect::ShaderMode::ClampToBorderLinear;
    const bool borderNearestX =
        sampling.shaderModeX == TiledTextureEffect::ShaderMode::ClampToBorderNearest;
    const bool borderNearestY =
        sampling.shaderModeY == TiledTextureEffect::ShaderMode::ClampToBorderNearest;
    // The uniform handles, under names of their own: the member `subset` is the CPU-side rect.
    const auto subsetValue = ids.subset.valid() ? ids.subset : ctx.zero();
    const auto clamp = ids.clamp.valid() ? ids.clamp : ctx.zero();
    const bool hasDimensions = ids.dimensions.valid();
    // Only a read that normalizes carries the dimensions; the handle stays invalid otherwise and
    // every reader below guards on the flag first.
    auto dimensions = hasDimensions ? ids.dimensions : Value<Float2>();
    if (ctx.hasSampler(sampler)) {
      Value<Float4> strictSubset = {};
      if (constraint == SrcRectConstraint::Strict) {
        strictSubset = ctx.strictSubset();
        if (strictSubset.valid() && hasDimensions) {
          const auto low = strictSubset.xy() / dimensions;
          const auto high = strictSubset.zw() / dimensions;
          strictSubset = ctx.construct<Float4>(low.x(), low.y(), high.x(), high.y());
        }
      }
      // Every branch the read takes on a literal flag is decided here, so the shader only carries
      // the arithmetic the IR cannot spell: the axis map with its mod and step, the mixes, and the
      // seam blend that samples on a runtime condition.
      auto inCoord = texCoord;
      if (hasDimensions) {
        inCoord = texCoord / dimensions;
      }
      const auto axes =
          EmitTiledAxes(ctx, inCoord, subsetValue, clamp, useClamp, strictSubset, dimensions,
                        hasDimensions, sampling.shaderModeX, sampling.shaderModeY);
      auto color = EmitTiledSeamBlend(ctx, sampler, axes, clamp, useClamp, dimensions,
                                      hasDimensions, modeX, modeY);
      color = EmitTiledSeamAndBorder(ctx, sampler, color, axes, clamp, dimensions, hasDimensions,
                                     repeatX, repeatY, borderLinearX, borderLinearY, borderNearestX,
                                     borderNearestY, inCoord, subsetValue);
      // The channel selection is applied once, over the finished color: the taps above read raw
      // texels, so moving the selection onto a single tap would change which channels the seam
      // blend mixes.
      textureValue = ctx.applySamplerSwizzle(sampler, color);
    }
  }
  if (textureValue.valid()) {
    // A top-level emission has no input value: the text route multiplies by the literal
    // vec4(1.0), so the IR falls back to the same constant instead of skipping the output.
    const auto input = ctx.inputOrWhite();
    const auto result = textureProxy->isAlphaOnly()
                            ? AlphaModulateOp::Emit(ctx, textureValue, input)
                            : MulAlphaOp::Emit(ctx, textureValue, input);
    return result;
  }
  return ctx.zero();
}

}  // namespace tgfx
