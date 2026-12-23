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

TiledTextureEffect::Axis TiledTextureEffect::Axis::Make(ShaderMode mode) {
  switch (mode) {
    case ShaderMode::None:
      return {Transform::PassThrough, Edge::None};
    case ShaderMode::Clamp:
      return {Transform::PassThrough, Edge::Clamp};
    case ShaderMode::RepeatNearestNone:
      return {Transform::Repeat, Edge::Clamp};
    case ShaderMode::RepeatLinearNone:
      return {Transform::Repeat, Edge::RepeatLinear};
    case ShaderMode::RepeatLinearMipmap:
      return {Transform::RepeatMipmap, Edge::RepeatLinear};
    case ShaderMode::RepeatNearestMipmap:
      return {Transform::RepeatMipmap, Edge::Clamp};
    case ShaderMode::MirrorRepeat:
      return {Transform::Mirror, Edge::Clamp};
    case ShaderMode::ClampToBorderNearest:
      return {Transform::PassThrough, Edge::BorderNearest};
    case ShaderMode::ClampToBorderLinear:
      return {Transform::PassThrough, Edge::BorderLinear};
  }
  DEBUG_ASSERT(false);
  return {};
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
  bytesKey->write(sampling.shaderKey(constraint));
}

namespace {

using ShaderPlan = TiledTextureEffect::ShaderPlan;
using Transform = TiledTextureEffect::Axis::Transform;
using Edge = TiledTextureEffect::Axis::Edge;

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

struct AxisCoord {
  Value<Float1> coord;
  Value<Float1> extra;
  Value<Float1> weight;
};

AxisCoord EmitAxisCoord(ShaderCtx& ctx, Value<Float1> coord, Value<Float1> lo, Value<Float1> hi,
                        Transform transform) {
  switch (transform) {
    case Transform::PassThrough:
      return {coord, {}, {}};
    case Transform::Repeat:
      return {ops::TiledAxisCoordRepeatNone(ctx, coord, lo, hi).x(), {}, {}};
    case Transform::RepeatMipmap: {
      const auto seam = ops::TiledAxisCoordRepeatMipmap(ctx, coord, lo, hi);
      return {seam.x(), seam.y(), seam.z()};
    }
    case Transform::Mirror:
      return {ops::TiledAxisCoordMirrorRepeat(ctx, coord, lo, hi).x(), {}, {}};
  }
  return {};
}

/// One tiled read's per-axis state: the axis transforms, the clamped pair and the scaled pair the
/// tap reads. The clamped value is what the seam blend and the border passes compare against.
struct TiledAxisPair {
  AxisCoord axisX = {};
  AxisCoord axisY = {};
  Value<Float2> clamped = {};
  Value<Float2> scaled = {};
};

/// Runs both axis transforms over the input coordinate, applies the draw-level clamp and the
/// strict-subset clamp, and scales the result back to the read's coordinate space. The clamp
/// operator is emitted only for the axes whose mode uses one, so an axis that passes through keeps
/// its coordinate and never reaches the operator.
TiledAxisPair EmitTiledAxes(ShaderCtx& ctx, Value<Float2> inCoord, Value<Float4> subsetValue,
                            Value<Float4> clamp, Value<Float4> strictSubset,
                            Value<Float2> dimensions, const ShaderPlan& plan) {
  const auto axisX = EmitAxisCoord(ctx, inCoord.x(), Component(subsetValue, "x"),
                                   Component(subsetValue, "z"), plan.x.transform);
  const auto axisY = EmitAxisCoord(ctx, inCoord.y(), Component(subsetValue, "y"),
                                   Component(subsetValue, "w"), plan.y.transform);
  auto clamped = inCoord;
  if (plan.x.needsClamp() && plan.y.needsClamp()) {
    // Keep unwrapped coordinates as a vector, especially inside a blur's tap loop.
    if (plan.x.transform != Transform::PassThrough || plan.y.transform != Transform::PassThrough) {
      clamped = ctx.construct<Float2>(axisX.coord, axisY.coord);
    }
    clamped = ops::ClampSubset(ctx, clamped, clamp);
  } else if (plan.x.needsClamp()) {
    clamped = ctx.construct<Float2>(ops::TiledAxisClamp(ctx, axisX.coord, clamp.x(), clamp.z()),
                                    axisY.coord);
  } else if (plan.y.needsClamp()) {
    clamped = ctx.construct<Float2>(axisX.coord,
                                    ops::TiledAxisClamp(ctx, axisY.coord, clamp.y(), clamp.w()));
  }
  if (strictSubset.valid()) {
    clamped = ops::ClampSubset(ctx, clamped, strictSubset);
  }
  return {axisX, axisY, clamped, ScaledByDimensions(clamped, dimensions, plan.dimension)};
}

/// Reads the base tap and, for an axis whose mode carries a mipmap seam, the seam-center taps and
/// their blend. An axis without a seam keeps its clamped coordinate.
Value<Float4> EmitTiledSeamBlend(ShaderCtx& ctx, SamplerHandle sampler, const TiledAxisPair& axes,
                                 Value<Float4> clamp, Value<Float2> dimensions,
                                 const ShaderPlan& plan) {
  auto extraX = axes.axisX.extra;
  if (plan.x.mipmapSeam()) {
    extraX = ops::TiledAxisClamp(ctx, extraX, Component(clamp, "x"), Component(clamp, "z"));
  }
  auto extraY = axes.axisY.extra;
  if (plan.y.mipmapSeam()) {
    extraY = ops::TiledAxisClamp(ctx, extraY, Component(clamp, "y"), Component(clamp, "w"));
  }
  const auto weightX = axes.axisX.weight;
  const auto weightY = axes.axisY.weight;
  const auto base = ctx.sample(sampler, axes.scaled);
  auto color = base;
  const auto clampedXValue = axes.clamped.x();
  const auto clampedYValue = axes.clamped.y();
  if (plan.x.mipmapSeam() && plan.y.mipmapSeam()) {
    const auto tapX = ScaledByDimensions(ctx.construct<Float2>(extraX, clampedYValue), dimensions,
                                         plan.dimension);
    const auto tapY = ScaledByDimensions(ctx.construct<Float2>(clampedXValue, extraY), dimensions,
                                         plan.dimension);
    const auto tapXY =
        ScaledByDimensions(ctx.construct<Float2>(extraX, extraY), dimensions, plan.dimension);
    color = ops::TiledBlend4(ctx, base, ctx.sample(sampler, tapX), ctx.sample(sampler, tapY),
                             ctx.sample(sampler, tapXY), weightX, weightY);
  } else if (plan.x.mipmapSeam()) {
    const auto tapX = ScaledByDimensions(ctx.construct<Float2>(extraX, clampedYValue), dimensions,
                                         plan.dimension);
    color = ops::TiledBlend2(ctx, base, ctx.sample(sampler, tapX), weightX);
  } else if (plan.y.mipmapSeam()) {
    const auto tapY = ScaledByDimensions(ctx.construct<Float2>(clampedXValue, extraY), dimensions,
                                         plan.dimension);
    color = ops::TiledBlend2(ctx, base, ctx.sample(sampler, tapY), weightY);
  }
  return color;
}

// Only the texture read moves when derivatives require uniform execution.
Value<Float4> BlendRepeatTap(ShaderCtx& ctx, SamplerHandle sampler, Value<Float2> coord,
                             const char* name, Value<Float1> error, Value<Float1> zero,
                             Value<Float4> base) {
  const bool prefetch = ctx.requiresUniformControlFlow();
  const auto texel = prefetch ? ctx.sample(sampler, coord, name) : Value<Float4>();
  return ctx.when(NotEqual(error, zero), base, [&] {
    const auto tap = prefetch ? texel : ctx.sample(sampler, coord, name);
    return ops::TiledBlend2(ctx, base, tap, error);
  });
}

/// The repeat seam blend and the two border passes on top of the seam-blended color. The seam
/// blend and the linear border read the clamp overshoot; the border passes read the unclamped
/// coordinate and the subset handle.
Value<Float4> EmitTiledSeamAndBorder(ShaderCtx& ctx, SamplerHandle sampler, Value<Float4> color,
                                     const TiledAxisPair& axes, Value<Float4> clamp,
                                     Value<Float2> dimensions, const ShaderPlan& plan,
                                     Value<Float2> inCoord, Value<Float4> subsetValue) {
  const auto clampedXValue = axes.clamped.x();
  const auto clampedYValue = axes.clamped.y();
  // The seam blend and the linear border read the clamp overshoot.
  const auto errX = axes.axisX.coord - clampedXValue;
  const auto errY = axes.axisY.coord - clampedYValue;
  if (plan.x.edge == Edge::RepeatLinear || plan.y.edge == Edge::RepeatLinear) {
    const auto zero = ctx.constant(0.0f);
    const auto repeatCoordX =
        plan.x.edge == Edge::RepeatLinear
            ? ops::TiledRepeatCoord(ctx, errX, Component(clamp, "x"), Component(clamp, "z"))
            : zero;
    const auto repeatCoordY =
        plan.y.edge == Edge::RepeatLinear
            ? ops::TiledRepeatCoord(ctx, errY, Component(clamp, "y"), Component(clamp, "w"))
            : zero;
    // A tap lands in a local of its own name, so the shader declares it on the read.
    const auto readAt = [&](const char* name, Value<Float1> x, Value<Float1> y) {
      const auto coord =
          ScaledByDimensions(ctx.construct<Float2>(x, y), dimensions, plan.dimension);
      return ctx.sample(sampler, coord, name);
    };
    if (plan.x.edge == Edge::RepeatLinear && plan.y.edge == Edge::RepeatLinear) {
      color =
          ops::TiledRepeatBlendBoth(ctx, color, readAt("repeatReadX", repeatCoordX, clampedYValue),
                                    readAt("repeatReadY", clampedXValue, repeatCoordY),
                                    readAt("repeatReadXY", repeatCoordX, repeatCoordY), errX, errY);
    } else {
      const bool alongX = plan.x.edge == Edge::RepeatLinear;
      const auto err = alongX ? errX : errY;
      const auto readX = alongX ? repeatCoordX : clampedXValue;
      const auto readY = alongX ? clampedYValue : repeatCoordY;
      const auto readName = alongX ? "repeatReadX" : "repeatReadY";
      const auto coord =
          ScaledByDimensions(ctx.construct<Float2>(readX, readY), dimensions, plan.dimension);
      color = BlendRepeatTap(ctx, sampler, coord, readName, err, zero, color);
    }
  }
  if (plan.x.edge == Edge::BorderLinear && plan.y.edge == Edge::BorderLinear) {
    color = ops::TiledBorderLinearBoth(ctx, color, errX, errY);
  } else if (plan.x.edge == Edge::BorderLinear) {
    color = ops::TiledBorderLinearX(ctx, color, errX);
  } else if (plan.y.edge == Edge::BorderLinear) {
    color = ops::TiledBorderLinearY(ctx, color, errY);
  }
  if (plan.x.edge == Edge::BorderNearest && plan.y.edge == Edge::BorderNearest) {
    color = ops::TiledBorderNearestBoth(ctx, color, inCoord, subsetValue);
  } else if (plan.x.edge == Edge::BorderNearest) {
    color = ops::TiledBorderNearestX(ctx, color, inCoord, subsetValue);
  } else if (plan.y.edge == Edge::BorderNearest) {
    color = ops::TiledBorderNearestY(ctx, color, inCoord, subsetValue);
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

TiledTextureEffect::UniformIds TiledTextureEffect::initUniform(ShaderCtx& ctx,
                                                               const ShaderPlan& plan) {
  UniformIds ids = {};
  if (plan.subset()) {
    ids.subset = FSubsetParameters::declare(ctx).Subset;
  }
  if (plan.clamp()) {
    ids.clamp = FClampParameters::declare(ctx).Clamp;
  }
  if (plan.dimension) {
    ids.dimensions = FDimensionParameters::declare(ctx).Dimension;
  }
  return ids;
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
  const auto plan = sampling.plan(textureView->getTexture()->type());
  if (plan.dimension) {
    auto dimensions = textureView->getTextureCoord(1.f, 1.f);
    FDimensionParameters dimensionParams = {};
    dimensionParams.Dimension = {dimensions.x, dimensions.y};
    dimensionParams.upload(fragmentUniformData);
  }
  if (plan.subset()) {
    FSubsetParameters subsetParams = {};
    subsetParams.Subset = SubsetRect(textureView, plan.dimension, sampling.shaderSubset);
    subsetParams.upload(fragmentUniformData);
  }
  if (plan.clamp()) {
    FClampParameters clampParams = {};
    clampParams.Clamp = SubsetRect(textureView, plan.dimension, sampling.shaderClamp);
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
    const auto plan = sampling.plan(textureView->getTexture()->type());
    const auto ids = initUniform(ctx, plan);
    // The uniform handles, under names of their own: the member `subset` is the CPU-side rect.
    const auto subsetValue = ids.subset.valid() ? ids.subset : ctx.zero();
    const auto clamp = ids.clamp.valid() ? ids.clamp : ctx.zero();
    const auto dimensions = ids.dimensions;
    if (ctx.hasSampler(sampler)) {
      Value<Float4> strictSubset = {};
      if (constraint == SrcRectConstraint::Strict) {
        strictSubset = ctx.strictSubset();
        if (strictSubset.valid() && plan.dimension) {
          const auto low = strictSubset.xy() / dimensions;
          const auto high = strictSubset.zw() / dimensions;
          strictSubset = ctx.construct<Float4>(low.x(), low.y(), high.x(), high.y());
        }
      }
      // Every branch the read takes on a literal flag is decided here, so the shader only carries
      // the arithmetic the IR cannot spell: the axis map with its mod and step, the mixes, and the
      // seam blend that samples on a runtime condition.
      auto inCoord = texCoord;
      if (plan.dimension) {
        inCoord = texCoord / dimensions;
      }
      const auto axes =
          EmitTiledAxes(ctx, inCoord, subsetValue, clamp, strictSubset, dimensions, plan);
      auto color = EmitTiledSeamBlend(ctx, sampler, axes, clamp, dimensions, plan);
      color = EmitTiledSeamAndBorder(ctx, sampler, color, axes, clamp, dimensions, plan, inCoord,
                                     subsetValue);
      // The channel selection is applied once, over the finished color: the taps above read raw
      // texels, so moving the selection onto a single tap would change which channels the seam
      // blend mixes.
      textureValue = ctx.applySamplerSwizzle(sampler, color);
    }
  }
  if (!textureValue.valid()) {
    return ctx.zero();
  }
  if (textureProxy->isAlphaOnly()) {
    return ops::AlphaModulate(ctx, textureValue, ctx.inputOrWhite());
  }
  return ctx.hasInput() ? textureValue * ctx.input().a() : textureValue;
}

}  // namespace tgfx
