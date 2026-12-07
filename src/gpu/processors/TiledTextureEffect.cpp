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
#include "gpu/emit/ProgramIREmit.h"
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

// TextureView::getTextureCoord for a single-plane view: normalized for 2D textures, unnormalized
// for rectangle textures.
static Point SourceTextureCoord(const TiledTextureEffect::SamplingSource& source, float x,
                                float y) {
  if (source.type == TextureType::Rectangle) {
    return {x, y};
  }
  return {x / static_cast<float>(source.width), y / static_cast<float>(source.height)};
}

static Rect ResolveShaderRect(const TiledTextureEffect::SamplingSource& source, Rect rect,
                              bool usesShaderDimensions) {
  if (source.origin == ImageOrigin::BottomLeft) {
    auto height = static_cast<float>(source.height);
    rect.top = height - rect.top;
    rect.bottom = height - rect.bottom;
    std::swap(rect.top, rect.bottom);
  }
  if (!usesShaderDimensions && source.type != TextureType::Rectangle) {
    auto leftTop = SourceTextureCoord(source, rect.left, rect.top);
    auto rightBottom = SourceTextureCoord(source, rect.right, rect.bottom);
    rect = {leftTop.x, leftTop.y, rightBottom.x, rightBottom.y};
  }
  return rect;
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

TiledTextureEffect::ResolvedSampling TiledTextureEffect::makeResolvedSampling(
    const SamplingSource& source) const {
  Sampling sampling(source, samplerState, subset);
  ResolvedSampling resolved = {};
  resolved.hardwareSampler = sampling.hardwareSampler;
  resolved.shaderModeX = sampling.shaderModeX;
  resolved.shaderModeY = sampling.shaderModeY;
  resolved.usesShaderDimensions = (ShaderModeRequiresUnormCoord(resolved.shaderModeX) ||
                                   ShaderModeRequiresUnormCoord(resolved.shaderModeY)) &&
                                  source.type != TextureType::Rectangle;
  if (resolved.usesShaderDimensions) {
    resolved.shaderDimensions = SourceTextureCoord(source, 1.f, 1.f);
  }
  resolved.shaderSubset =
      ResolveShaderRect(source, sampling.shaderSubset, resolved.usesShaderDimensions);
  resolved.shaderClamp =
      ResolveShaderRect(source, sampling.shaderClamp, resolved.usesShaderDimensions);
  resolved.strict = constraint == SrcRectConstraint::Strict;
  resolved.coordMatrix = coordTransform.matrix;
  resolved.hasPerspective = coordTransform.matrix.hasPerspective();
  resolved.alphaOnly = textureProxy->isAlphaOnly();
  resolved.textureOrigin = source.origin;
  return resolved;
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
  return makeResolvedSampling(source).hardwareSampler;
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
constexpr int kAxisModeMipmapSeam = 2;

Value<Float1> Component(ProgramIRBuilder* ir, ValueID value, const char* channel) {
  return Value<Float1>::Make(ir, ir->CreateSwizzle(value, channel));
}

// A unorm coordinate becomes a pixel coordinate once the texture dimensions are known; a read
// that never normalizes leaves its coordinate alone.
Value<Float2> ScaledByDimensions(ProgramIRBuilder* ir, Value<Float2> coord, ValueID dimensions,
                                 bool hasDimensions) {
  if (!hasDimensions) {
    return coord;
  }
  return coord * Value<Float2>::Make(ir, dimensions);
}

// One tap of the tiled read. It goes through the IR sample node, which picks the 2D, rectangle or
// external reader from the sampler value's own type: no other tiled step names a sampler type.
Value<Float4> TiledTap(ProgramIRBuilder* ir, ValueID sampler, Value<Float2> coord) {
  return Value<Float4>::Make(ir, ir->CreateTextureSample(sampler, coord.id(), "tiledTap"));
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

TiledTextureEffect::UniformIds TiledTextureEffect::initUniform(EmitArgs& args,
                                                               const TextureView* textureView,
                                                               const Sampling& sampling,
                                                               const bool useClamp[2]) const {
  const auto flags = uniformFlags(sampling, textureView, useClamp);
  UniformIds ids = {};
  if (flags.subset) {
    ids.subset = FSubsetParameters::declare(args.irBuilder).Subset.id();
  }
  if (flags.clamp) {
    ids.clamp = FClampParameters::declare(args.irBuilder).Clamp.id();
  }
  if (flags.dimension) {
    ids.dimensions = FDimensionParameters::declare(args.irBuilder).Dimension.id();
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

bool TiledTextureEffect::describeTiledRead(EmitArgs& args, SamplerHandle sampler,
                                           TiledReadDescription* description) const {
  auto textureView = getTextureView();
  if (textureView == nullptr || isStrict() || isAlphaOnly() || hasPerspective()) {
    return false;
  }
  const auto samplerVar = args.programBuilder->samplerVariable(sampler);
  if (samplerVar.type() != SLType::Texture2DSampler) {
    return false;
  }
  Sampling sampling(textureView, samplerState, subset);
  if (sampling.shaderModeX == ShaderMode::None && sampling.shaderModeY == ShaderMode::None) {
    // No tiling to describe: the read is plain, and a caller that samples on this processor's
    // behalf may read the texture directly.
    description->plainRead = true;
    return true;
  }
  // The mipmap and clamp-to-border-nearest modes sample in ways the blur functions do not carry,
  // so those reads keep their own path. The linear border mode is described like the repeat modes:
  // its border pass is one of the shared tiling functions.
  const auto axisModeX = AxisModeOf(sampling.shaderModeX);
  const auto axisModeY = AxisModeOf(sampling.shaderModeY);
  if (axisModeX == 2 || axisModeY == 2 ||
      sampling.shaderModeX == ShaderMode::ClampToBorderNearest ||
      sampling.shaderModeY == ShaderMode::ClampToBorderNearest) {
    return false;
  }
  if (sampling.shaderModeX == ShaderMode::Clamp && sampling.shaderModeY == ShaderMode::Clamp) {
    // Both axes clamp: the effect's own emit reads without any tiling math, so the caller must too.
    description->plainRead = true;
    return true;
  }
  const bool useClamp[2] = {ShaderModeUsesClamp(sampling.shaderModeX),
                            ShaderModeUsesClamp(sampling.shaderModeY)};
  const auto ids = initUniform(args, textureView, sampling, useClamp);
  description->subset = ids.subset;
  description->clamp = ids.clamp;
  description->dimensions = ids.dimensions;
  // The shared mapping takes the shader-mode enumerators themselves, not the axis-coordinate
  // encoding the emit path uses for its literals.
  description->shaderModeX = static_cast<int>(sampling.shaderModeX);
  description->shaderModeY = static_cast<int>(sampling.shaderModeY);
  const bool repeatX = sampling.shaderModeX == ShaderMode::RepeatLinearNone ||
                       sampling.shaderModeX == ShaderMode::RepeatLinearMipmap;
  const bool repeatY = sampling.shaderModeY == ShaderMode::RepeatLinearNone ||
                       sampling.shaderModeY == ShaderMode::RepeatLinearMipmap;
  const bool borderLinearX = sampling.shaderModeX == ShaderMode::ClampToBorderLinear;
  const bool borderLinearY = sampling.shaderModeY == ShaderMode::ClampToBorderLinear;
  description->seamBlend = repeatX || repeatY;
  description->borderPass = borderLinearX || borderLinearY;
  return true;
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

void TiledTextureEffect::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    // The view is not ready: the read contributes nothing, but the stage still owes its output a
    // value, or the next link reads a local no statement writes.
    e.out(e.zero());
    return;
  }
  auto texCoordValue = EmitPerspCoordIR(e.ir, (*args.transformedCoords)[0]);
  if (args.coordinateOverride != INVALID_VALUE_ID) {
    texCoordValue = args.coordinateOverride;
  }
  Sampling sampling(textureView, samplerState, subset);
  const auto& sampler = (*args.textureSamplers)[0];
  const auto samplerVar = args.programBuilder->samplerVariable(sampler);
  ValueID textureValue = INVALID_VALUE_ID;
  if (sampling.shaderModeX == TiledTextureEffect::ShaderMode::None &&
      sampling.shaderModeY == TiledTextureEffect::ShaderMode::None) {
    if (args.samplerValue(sampler) != INVALID_VALUE_ID) {
      const auto coordValue = texCoordValue;
      textureValue = ApplyReadSwizzle(args.irBuilder,
                                      args.irBuilder->CreateTextureSample(
                                          args.samplerValue(sampler), coordValue, args.outputColor),
                                      args.programBuilder->samplerSwizzle(sampler));
    }
  } else {
    bool useClamp[2] = {ShaderModeUsesClamp(sampling.shaderModeX),
                        ShaderModeUsesClamp(sampling.shaderModeY)};
    const auto ids = initUniform(args, textureView, sampling, useClamp);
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
    auto ir = args.irBuilder;
    const auto subsetValue = ids.subset != INVALID_VALUE_ID ? ids.subset : ZeroColorIR(ir);
    const auto clampValue = ids.clamp != INVALID_VALUE_ID ? ids.clamp : ZeroColorIR(ir);
    const bool hasDimensions = ids.dimensions != INVALID_VALUE_ID;
    if (args.samplerValue(sampler) != INVALID_VALUE_ID) {
      const auto samplerValue = args.samplerValue(sampler);
      auto strictSubset = INVALID_VALUE_ID;
      if (constraint == SrcRectConstraint::Strict) {
        strictSubset = args.inputSubsetValue;
        if (strictSubset != INVALID_VALUE_ID && hasDimensions) {
          const auto low = ir->CreateBinary(IRBinaryOp::Div, ir->CreateSwizzle(strictSubset, "xy"),
                                            ids.dimensions);
          const auto high = ir->CreateBinary(IRBinaryOp::Div, ir->CreateSwizzle(strictSubset, "zw"),
                                             ids.dimensions);
          strictSubset = ir->CreateConstruct(SLType::Float4, {low, high});
        }
      }
      // Every branch the read takes on a literal flag is decided here, so the shader only carries
      // the arithmetic the IR cannot spell: the axis map with its mod and step, the mixes, and the
      // seam blend that samples on a runtime condition.
      auto inCoord = Value<Float2>::Make(ir, texCoordValue);
      if (hasDimensions) {
        inCoord = Value<Float2>::Make(
            ir, ir->CreateBinary(IRBinaryOp::Div, texCoordValue, ids.dimensions));
      }
      const auto axisX = TiledAxisCoordOp::Emit(ir, inCoord.x(), Component(ir, subsetValue, "x"),
                                                Component(ir, subsetValue, "z"), modeX);
      const auto axisY = TiledAxisCoordOp::Emit(ir, inCoord.y(), Component(ir, subsetValue, "y"),
                                                Component(ir, subsetValue, "w"), modeY);
      auto clampedX = TiledAxisClampOp::Emit(ir, axisX.x(), Component(ir, clampValue, "x"),
                                             Component(ir, clampValue, "z"), useClamp[0] ? 1 : 0);
      auto clampedY = TiledAxisClampOp::Emit(ir, axisY.x(), Component(ir, clampValue, "y"),
                                             Component(ir, clampValue, "w"), useClamp[1] ? 1 : 0);
      auto clamped = e.vec2(clampedX, clampedY);
      if (strictSubset != INVALID_VALUE_ID) {
        clamped = ClampSubsetOp::Emit(ir, clamped, Value<Float4>::Make(ir, strictSubset));
      }
      const auto scaled = ScaledByDimensions(ir, clamped, ids.dimensions, hasDimensions);
      // The mipmap seam (axis mode 2) reads a second tap at the seam center, clamped like the
      // primary one.
      auto extraX = axisX.y();
      if (modeX == kAxisModeMipmapSeam) {
        extraX = TiledAxisClampOp::Emit(ir, extraX, Component(ir, clampValue, "x"),
                                        Component(ir, clampValue, "z"), useClamp[0] ? 1 : 0);
      }
      auto extraY = axisY.y();
      if (modeY == kAxisModeMipmapSeam) {
        extraY = TiledAxisClampOp::Emit(ir, extraY, Component(ir, clampValue, "y"),
                                        Component(ir, clampValue, "w"), useClamp[1] ? 1 : 0);
      }
      const auto weightX = axisX.z();
      const auto weightY = axisY.z();
      const auto base = TiledTap(ir, samplerValue, scaled);
      auto color = base.id();
      const auto clampedXValue = clamped.x();
      const auto clampedYValue = clamped.y();
      if (modeX == kAxisModeMipmapSeam && modeY == kAxisModeMipmapSeam) {
        const auto tapX =
            ScaledByDimensions(ir, e.vec2(extraX, clampedYValue), ids.dimensions, hasDimensions);
        const auto tapY =
            ScaledByDimensions(ir, e.vec2(clampedXValue, extraY), ids.dimensions, hasDimensions);
        const auto tapXY =
            ScaledByDimensions(ir, e.vec2(extraX, extraY), ids.dimensions, hasDimensions);
        color = TiledBlend4Op::Emit(ir, base, TiledTap(ir, samplerValue, tapX),
                                    TiledTap(ir, samplerValue, tapY),
                                    TiledTap(ir, samplerValue, tapXY), weightX, weightY)
                    .id();
      } else if (modeX == kAxisModeMipmapSeam) {
        const auto tapX =
            ScaledByDimensions(ir, e.vec2(extraX, clampedYValue), ids.dimensions, hasDimensions);
        color = TiledBlend2Op::Emit(ir, base, TiledTap(ir, samplerValue, tapX), weightX).id();
      } else if (modeY == kAxisModeMipmapSeam) {
        const auto tapY =
            ScaledByDimensions(ir, e.vec2(clampedXValue, extraY), ids.dimensions, hasDimensions);
        color = TiledBlend2Op::Emit(ir, base, TiledTap(ir, samplerValue, tapY), weightY).id();
      }
      // The seam blend and the linear border read the clamp overshoot.
      const auto errX = Value<Float1>::Make(
          ir, ir->CreateBinary(IRBinaryOp::Sub, axisX.x().id(), clampedXValue.id()));
      const auto errY = Value<Float1>::Make(
          ir, ir->CreateBinary(IRBinaryOp::Sub, axisY.x().id(), clampedYValue.id()));
      if (repeatX || repeatY) {
        const auto zero = ir->CreateConstant(0.0f);
        const auto repeatCoordX =
            repeatX ? TiledRepeatCoordOp::Emit(ir, errX, Component(ir, clampValue, "x"),
                                               Component(ir, clampValue, "z"))
                          .id()
                    : zero;
        const auto repeatCoordY =
            repeatY ? TiledRepeatCoordOp::Emit(ir, errY, Component(ir, clampValue, "y"),
                                               Component(ir, clampValue, "w"))
                          .id()
                    : zero;
        const auto repeatCoord = ScaledByDimensions(
            ir,
            Value<Float2>::Make(ir,
                                ir->CreateConstruct(SLType::Float2, {repeatCoordX, repeatCoordY})),
            ids.dimensions, hasDimensions);
        const auto colorValue = Value<Float4>::Make(ir, color);
        const auto repeatOnX = repeatX ? 1 : 0;
        const auto repeatOnY = repeatY ? 1 : 0;
        // The seam blend is the one tiled step that keeps its sampler, so it is also the one
        // step that picks a body per sampler type. Every other step is type-neutral and the taps
        // above went through the IR sample node.
        const auto samplerType = args.programBuilder->samplerVariable(sampler).type();
        if (samplerType == SLType::Texture2DRectSampler) {
          color = TiledRepeatBlendRectOp::Emit(ir, Value<Texture2DRect>::Make(ir, samplerValue),
                                               colorValue, scaled, repeatCoord, errX, errY,
                                               repeatOnX, repeatOnY)
                      .id();
        } else if (samplerType == SLType::TextureExternalSampler) {
          color = TiledRepeatBlendExternalOp::Emit(
                      ir, Value<TextureExternal>::Make(ir, samplerValue), colorValue, scaled,
                      repeatCoord, errX, errY, repeatOnX, repeatOnY)
                      .id();
        } else {
          color = TiledRepeatBlendOp::Emit(ir, Value<Texture2D>::Make(ir, samplerValue), colorValue,
                                           scaled, repeatCoord, errX, errY, repeatOnX, repeatOnY)
                      .id();
        }
      }
      if (borderLinearX || borderLinearY) {
        color = TiledBorderLinearOp::Emit(ir, Value<Float4>::Make(ir, color), errX, errY,
                                          borderLinearX ? 1 : 0, borderLinearY ? 1 : 0)
                    .id();
      }
      if (borderNearestX || borderNearestY) {
        color = TiledBorderNearestOp::Emit(ir, Value<Float4>::Make(ir, color),
                                           Value<Float2>::Make(ir, inCoord.id()),
                                           Value<Float4>::Make(ir, subsetValue),
                                           borderNearestX ? 1 : 0, borderNearestY ? 1 : 0)
                    .id();
      }
      textureValue = color;
      textureValue =
          ApplyReadSwizzle(ir, textureValue, args.programBuilder->samplerSwizzle(sampler));
    }
  }
  if (textureValue != INVALID_VALUE_ID) {
    // A top-level emission has no input value: the text route multiplies by the literal
    // vec4(1.0), so the IR falls back to the same constant instead of skipping the output.
    const auto color = Value<Float4>::Make(e.ir, textureValue);
    const auto input = e.inputOrWhite();
    const auto result = textureProxy->isAlphaOnly() ? AlphaModulateOp::Emit(e.ir, color, input)
                                                    : MulAlphaOp::Emit(e.ir, color, input);
    e.out(args.isCoverage ? result.aaaa() : result);
  }
}

}  // namespace tgfx
