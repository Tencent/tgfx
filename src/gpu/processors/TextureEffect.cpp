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

#include "TextureEffect.h"
#include <algorithm>
#include <unordered_map>
#include "GeneratedOps.gen.h"
#include "core/utils/ColorSpaceHelper.h"
#include "core/utils/Log.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ProxyProvider.h"
#include "gpu/emit/TextureRead.h"

namespace tgfx {

PlacementPtr<FragmentProcessor> TextureEffect::Make(BlockAllocator* allocator,
                                                    std::shared_ptr<TextureProxy> proxy,
                                                    const SamplingArgs& args,
                                                    const Matrix* uvMatrix, bool forceAsMask) {
  if (proxy == nullptr) {
    return nullptr;
  }
  auto isAlphaOnly = proxy->isAlphaOnly();
  auto processor = MakeRGBAAA(allocator, proxy, args, {}, uvMatrix);
  if (forceAsMask && !isAlphaOnly) {
    processor = FragmentProcessor::MulInputByChildAlpha(allocator, std::move(processor));
  }
  return processor;
}

TextureEffect::TextureEffect(std::shared_ptr<TextureProxy> proxy, const SamplerState& samplerState,
                             SrcRectConstraint constraint, const Point& alphaStart,
                             const Matrix& uvMatrix, const std::optional<Rect>& subset)
    : FragmentProcessor(ClassID()), textureProxy(std::move(proxy)), samplerState(samplerState),
      constraint(constraint), alphaStart(alphaStart),
      coordTransform(uvMatrix, textureProxy.get(), alphaStart), subset(subset) {
  addCoordTransform(&coordTransform);
}

size_t TextureEffect::onCountTextureSamplers() const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return 0;
  }
  if (textureView->isYUV()) {
    return reinterpret_cast<YUVTextureView*>(textureView)->textureCount();
  }
  return 1;
}

std::shared_ptr<Texture> TextureEffect::onTextureAt(size_t index) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return nullptr;
  }
  if (textureView->isYUV()) {
    return reinterpret_cast<YUVTextureView*>(textureView)->getTextureAt(index);
  }
  return textureView->getTexture();
}

TextureView* TextureEffect::getTextureView() const {
  return textureProxy->getTextureView().get();
}

YUVTextureView* TextureEffect::getYUVTexture() const {
  auto textureView = textureProxy->getTextureView().get();
  if (textureView && textureView->isYUV()) {
    return reinterpret_cast<YUVTextureView*>(textureView);
  }
  return nullptr;
}

bool TextureEffect::isYUV() const {
  return getYUVTexture() != nullptr;
}

bool TextureEffect::isAlphaOnly() const {
  return textureProxy->isAlphaOnly();
}

bool TextureEffect::needSubset() const {
  auto bounds = Rect::MakeWH(textureProxy->width(), textureProxy->height());
  if (subset.has_value() && !(*subset).contains(bounds)) {
    // if subset equal to bounds, we don't need to use subset.
    return true;
  }
  auto textureView = getTextureView();
  if (textureProxy->width() != textureView->width() ||
      textureProxy->height() != textureView->height()) {
    // If the texture size is different from the proxy size, we need to use subset.
    return true;
  }
  auto type = textureView->getTexture()->type();
  if (type == TextureType::External) {
    // The descriptor size of external (OES) textures may not match the actual size of the
    // underlying buffer, which can hold unstable padding outside the content bounds (for example,
    // SurfaceTexture buffers aligned by hardware decoders). Always clamp the sampling to the
    // content bounds to prevent bilinear filtering from reaching the padding area.
    return true;
  }
  return false;
}

void TextureEffect::onComputeProcessorKey(BytesKey* bytesKey) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return;
  }
  uint32_t flags = alphaStart == Point::Zero() ? 1 : 0;
  // Sometimes textureProxy->isAlphaOnly() != texture->isAlphaOnly(), we use
  // textureProxy->isAlphaOnly() to determine the alpha-only flag.
  flags |= textureProxy->isAlphaOnly() ? 2 : 0;
  auto yuvTexture = getYUVTexture();
  if (yuvTexture) {
    flags |= yuvTexture->yuvFormat() == YUVFormat::I420 ? 0 : 4;
    flags |= IsLimitedYUVColorRange(yuvTexture->yuvColorSpace()) ? 0 : 8;
  }
  flags |= needSubset() ? 16 : 0;
  flags |= constraint == SrcRectConstraint::Strict ? 32 : 0;
  bytesKey->write(flags);
}

namespace {
/// The typed Float3x3 field uploads through the Matrix overload, which writes the columns of
/// get9(); the conversion matrix is authored column by column, so it enters the Matrix transposed.
Matrix YUVConversionMatrix(YUVColorSpace yuvColorSpace) {
  const auto columns = GetYUVColorConversionMatrix(yuvColorSpace);
  float transposed[9] = {columns[0], columns[4], columns[8], columns[1], columns[5],
                         columns[9], columns[2], columns[6], columns[10]};
  Matrix matrix = {};
  matrix.set9(transposed);
  return matrix;
}
}  // namespace

namespace {

/// The YUV plane reader: the sampler slots and the builder the install walk produced, carried as
/// one context so the plane call sites stay one line each. The read swizzle follows the sampler
/// (the RG_88 chroma plane needs it for the following .ra to mean (U, V)).
struct YUVPlaneReader {
  ShaderCtx* ctx = nullptr;

  /// One plane sample into a component of a shared local: the read carries the plane sampler's own
  /// channel selection, and the selected channel lands in the destination's field.
  void Record(size_t samplerIndex, Value<Float2> coordinate, Local<Float3>& base,
              const char* swizzle, const char* field) const {
    const auto texel = ctx->sample(ctx->samplerHandle(samplerIndex), coordinate);
    // The plane layouts name their channels at the call site, so the selection is a runtime
    // spelling: a two-letter one carries two channels into adjacent fields.
    if (swizzle[1] == '\0') {
      base.assignComponent(field, ctx->select<Float1>(texel, swizzle));
    } else {
      base.assignComponent(field, ctx->select<Float2>(texel, swizzle));
    }
  }

  void RecordAlpha(size_t samplerIndex, Value<Float2> coordinate, Local<Float1>& base) const {
    base.assign(ctx->sample(ctx->samplerHandle(samplerIndex), coordinate).x());
  }
};

/// The YUV conversion tail: the operator call, the input modulation and the output store. The text
/// expression the old route printed here was never read, so only the IR remains.
Value<Float4> EmitYUVToRGB(ShaderCtx& ctx, Value<Float3> yuv, Value<Float1> yuvAlpha,
                           Value<Float3x3> matrix, const YUVTextureView* yuvTexture,
                           bool hasAlpha) {
  const bool limitedRange = IsLimitedYUVColorRange(yuvTexture->yuvColorSpace());
  // The text route appends the range bias only for a limited-range source and takes the alpha
  // branch only when the texture carries alpha, so each combination is its own operator and an
  // opaque source never reads the raw alpha.
  Value<Float4> output = {};
  if (hasAlpha) {
    output = limitedRange ? YUVToRGBLimitedAlphaOp::Emit(ctx, yuv, matrix, yuvAlpha)
                          : YUVToRGBFullAlphaOp::Emit(ctx, yuv, matrix, yuvAlpha);
  } else {
    output = limitedRange ? YUVToRGBLimitedOpaqueOp::Emit(ctx, yuv, matrix)
                          : YUVToRGBFullOpaqueOp::Emit(ctx, yuv, matrix);
  }
  // The paint's input modulation applies once, after the conversion has produced its color.
  if (ctx.hasInput()) {
    output = MulAlphaOp::Emit(ctx, output, ctx.input());
  }
  return output;
}

}  // namespace

PlacementPtr<FragmentProcessor> TextureEffect::MakeRGBAAA(BlockAllocator* allocator,
                                                          std::shared_ptr<TextureProxy> proxy,
                                                          const SamplingArgs& args,
                                                          const Point& alphaStart,
                                                          const Matrix* uvMatrix) {
  if (proxy == nullptr) {
    return nullptr;
  }
  auto matrix = uvMatrix ? *uvMatrix : Matrix::I();
  return allocator->make<TextureEffect>(std::move(proxy), args.sampling, args.constraint,
                                        alphaStart, matrix, args.sampleArea);
}

Value<Float4> TextureEffect::emitCode(ShaderCtx& ctx) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    // emit a transparent color as the output color.
    return ctx.zero();
  }
  if (textureView->isYUV()) {
    return emitYUVTextureCode(ctx);
  }
  return emitDefaultTextureCode(ctx);
}

Value<Float4> TextureEffect::emitDefaultTextureCode(ShaderCtx& ctx) const {
  const auto textureSampler = ctx.samplerHandle(0);
  if (!textureSampler.isValid()) {
    // The sampler the processor declares was not registered by the install walk: the tree and
    // the registration disagree, so emit a transparent pixel and report the offending processor
    // instead of dereferencing a missing sampler handle.
    LOGE("TextureEffect: no sampler registered for %s (view=%p); the draw renders transparent",
         name().c_str(), static_cast<const void*>(getTextureView()));
    return ctx.zero();
  }
  const auto texCoord = ctx.textureCoord(0);
  auto subset = Value<Float4>();
  if (needSubset()) {
    subset = FSubsetParameters::declare(ctx).Subset;
  }
  const auto strictSubset =
      SrcRectConstraint::Strict == constraint ? ctx.strictSubset() : Value<Float4>();
  // The clamps are composed before the read, strict first and then the draw subset, the order the
  // text route applied them. The sample itself only ever sees the final coordinate.
  const auto finalCoord = ctx.clampToSubsets(texCoord, strictSubset, subset);

  const bool alphaPlane = alphaStart != Point::Zero();
  auto color = ctx.sample(textureSampler, finalCoord);
  if (alphaPlane) {
    // The alpha plane lives in the same texture, so its read carries the same channel selection;
    // the combine premultiplies the color by the plane's red channel.
    const auto alphaCoord = finalCoord + FAlphaStartParameters::declare(ctx).AlphaStart;
    color = RGBAAACombineOp::Emit(ctx, color, ctx.sample(textureSampler, alphaCoord));
  }
  if (ctx.hasInput()) {
    const auto input = ctx.input();
    // An alpha-plane read always scales by the input alpha; a plain read of an alpha-only
    // texture scales the input by the texel's own alpha instead.
    color = !alphaPlane && textureProxy->isAlphaOnly() ? color.a() * input : color * input.a();
  }
  return color;
}

Value<Float4> TextureEffect::emitYUVTextureCode(ShaderCtx& ctx) const {
  auto yuvTexture = getYUVTexture();
  // A parent that samples this effect per tap (a blur) supplies the coordinate every read uses.
  const auto texCoord = ctx.textureCoord(0);
  auto subset = Value<Float4>();
  if (needSubset()) {
    subset = FSubsetParameters::declare(ctx).Subset;
  }
  const auto strictSubset =
      SrcRectConstraint::Strict == constraint ? ctx.strictSubset() : Value<Float4>();
  const auto finalCoord = ctx.clampToSubsets(texCoord, strictSubset, subset);
  // The plane samples accumulate into two shared locals created here: the three-channel yuv and
  // the alpha plane. Every plane write and the operator read share these values.
  auto yuvBase = ctx.local<Float3>();
  auto yuvAlpha = ctx.local<Float1>();
  const YUVPlaneReader reader{&ctx};
  reader.Record(0, finalCoord, yuvBase, "r", "x");
  if (yuvTexture->yuvFormat() == YUVFormat::I420) {
    reader.Record(1, ctx.clampToSubsets(texCoord, strictSubset, subset), yuvBase, "r", "y");
    reader.Record(2, ctx.clampToSubsets(texCoord, strictSubset, subset), yuvBase, "r", "z");
  } else if (yuvTexture->yuvFormat() == YUVFormat::NV12) {
    reader.Record(1, ctx.clampToSubsets(texCoord, strictSubset, subset), yuvBase, "ra", "yz");
  }
  const auto matrix = FYUVConversionParameters::declare(ctx).Mat3ColorConversion;
  if (alphaStart == Point::Zero()) {
    // No alpha plane was written, so nothing reads that local: reading an unwritten slot here
    // would print a load of an uninitialized value.
    return EmitYUVToRGB(ctx, yuvBase.read(), Value<Float1>(), matrix, yuvTexture, false);
  }
  reader.RecordAlpha(0, finalCoord + FAlphaStartParameters::declare(ctx).AlphaStart, yuvAlpha);
  return EmitYUVToRGB(ctx, yuvBase.read(), yuvAlpha.read(), matrix, yuvTexture, true);
}

void TextureEffect::onSetData(UniformData* /*vertexUniformData*/,
                              UniformData* fragmentUniformData) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return;
  }
  if (alphaStart != Point::Zero()) {
    auto alphaStartValue = textureView->getTextureCoord(alphaStart.x, alphaStart.y);
    FAlphaStartParameters alphaStartParams = {};
    alphaStartParams.AlphaStart = {alphaStartValue.x, alphaStartValue.y};
    alphaStartParams.upload(fragmentUniformData);
  }
  auto yuvTexture = getYUVTexture();
  if (yuvTexture) {
    FYUVConversionParameters conversionParams = {};
    conversionParams.Mat3ColorConversion = YUVConversionMatrix(yuvTexture->yuvColorSpace());
    conversionParams.upload(fragmentUniformData);
  }
  if (needSubset()) {
    auto subsetRect = subset.value_or(Rect::MakeWH(textureProxy->width(), textureProxy->height()));
    if (samplerState.magFilterMode == samplerState.minFilterMode &&
        samplerState.magFilterMode == FilterMode::Nearest) {
      subsetRect.roundOut();
    }
    auto type = textureView->getTexture()->type();
    // https://cs.android.com/android/platform/superproject/+/master:frameworks/native/libs/nativedisplay/surfacetexture/SurfaceTexture.cpp;l=275;drc=master;bpv=0;bpt=1
    // https://stackoverflow.com/questions/6023400/opengl-es-texture-coordinates-slightly-off
    // Normally this would just need to take 1/2 a texel off each end, but because the chroma
    // channels of YUV420 images are subsampled we may need to shrink the crop region by a whole
    // texel on each side.
    auto inset = type == TextureType::External ? 1.0f : 0.5f;
    subsetRect = subsetRect.makeInset(inset, inset);
    float rect[4] = {subsetRect.left, subsetRect.top, subsetRect.right, subsetRect.bottom};
    if (textureView->origin() == ImageOrigin::BottomLeft) {
      auto h = static_cast<float>(textureView->height());
      rect[1] = h - rect[1];
      rect[3] = h - rect[3];
      std::swap(rect[1], rect[3]);
    }
    if (type != TextureType::Rectangle) {
      auto lt = textureView->getTextureCoord(rect[0], rect[1]);
      auto rb = textureView->getTextureCoord(rect[2], rect[3]);
      rect[0] = lt.x;
      rect[1] = lt.y;
      rect[2] = rb.x;
      rect[3] = rb.y;
    }
    FSubsetParameters subsetParams = {};
    subsetParams.Subset = {rect[0], rect[1], rect[2], rect[3]};
    subsetParams.upload(fragmentUniformData);
  }
}

}  // namespace tgfx
