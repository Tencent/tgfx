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
#include "gpu/ShaderBuilder.h"
#include "gpu/emit/ProgramIREmit.h"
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
  const FragmentProcessor::TextureSamplers* textureSamplers = nullptr;

  /// One plane sample into a component of a shared local: the read carries the plane sampler's own
  /// channel selection, and the selected channel lands in the destination's field.
  void Record(size_t samplerIndex, Value<Float2> coordinate, Local<Float3>& base,
              const char* swizzle, const char* field) const {
    const auto sample = ctx->read((*textureSamplers)[samplerIndex], coordinate);
    // The plane layouts name their channels at the call site, so the selection is a runtime
    // spelling: a two-letter one carries two channels into adjacent fields.
    if (swizzle[1] == '\0') {
      base.assignComponent(field, Value<Float1>::Make(ctx->ir, ctx->ir->CreateSwizzle(sample.id(),
                                                                                     swizzle)));
    } else {
      base.assignComponent(field, Value<Float2>::Make(ctx->ir, ctx->ir->CreateSwizzle(sample.id(),
                                                                                     swizzle)));
    }
  }

  void RecordAlpha(size_t samplerIndex, Value<Float2> coordinate, Local<Float1>& base) const {
    base.assign(ctx->read((*textureSamplers)[samplerIndex], coordinate).x());
  }
};

/// The YUV conversion tail: the operator call, the input modulation and the output store. The text
/// expression the old route printed here was never read, so only the IR remains.
void EmitYUVToRGB(ShaderCtx& ctx, Value<Float3> yuv, Value<Float1> yuvAlpha,
                  Value<Float3x3> matrix, const YUVTextureView* yuvTexture, bool hasAlpha) {
  const int limitedRange = IsLimitedYUVColorRange(yuvTexture->yuvColorSpace()) ? 1 : 0;
  const auto alphaValue = hasAlpha ? yuvAlpha : ctx.constant(1.0f);
  auto output = YUVToRGBOp::Emit(ctx.ir, yuv, matrix, limitedRange, hasAlpha ? 1 : 0, alphaValue);
  // The paint's input modulation applies once, after the conversion has produced its color.
  if (ctx.hasInput()) {
    output = MulAlphaOp::Emit(ctx.ir, output, ctx.input());
  }
  ctx.out(output);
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

void TextureEffect::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    // emit a transparent color as the output color.
    e.out(e.zero());
    return;
  }
  if (textureView->isYUV()) {
    emitYUVTextureCode(args);
  } else {
    emitDefaultTextureCode(args);
  }
}

void TextureEffect::emitDefaultTextureCode(EmitArgs& args) const {
  auto& ctx = args.ctx;
  if (args.textureSamplers == nullptr || args.textureSamplers->count() == 0) {
    // The sampler the processor declares was not registered by the install walk: the tree and
    // the registration disagree, so emit a transparent pixel and report the offending processor
    // instead of dereferencing a missing sampler handle.
    LOGE("TextureEffect: no sampler registered for %s (view=%p); the draw renders transparent",
         name().c_str(), static_cast<const void*>(getTextureView()));
    return;
  }
  const auto textureSampler = (*args.textureSamplers)[0];
  auto texCoord = ctx.perspCoord(0);
  const auto overrideCoord = ctx.coordOverride();
  if (overrideCoord.valid()) {
    texCoord = overrideCoord;
  }
  auto subset = Value<Float4>();
  if (needSubset()) {
    subset = FSubsetParameters::declare(ctx.ir).Subset;
  }
  const auto strictSubset =
      SrcRectConstraint::Strict == constraint ? ctx.strictSubset() : Value<Float4>();
  // The clamps are composed before the read, strict first and then the draw subset, the order the
  // text route applied them. The sample itself only ever sees the final coordinate.
  const auto finalCoord = ctx.clampToSubsets(texCoord, strictSubset, subset);
  const auto readValue = ctx.read(textureSampler, finalCoord);
  if (alphaStart == Point::Zero()) {
    // The text route's epilogue modulates the read through tgfxMulAlpha/tgfxAlphaModulate; the
    // IR must record the same call or the printed body skips the modulation entirely.
    auto result = readValue;
    if (ctx.hasInput()) {
      result = textureProxy->isAlphaOnly() ? AlphaModulateOp::Emit(ctx.ir, readValue, ctx.input())
                                           : MulAlphaOp::Emit(ctx.ir, readValue, ctx.input());
    }
    ctx.out(result);
    return;
  }
  // The alpha plane lives in the same texture, so the read carries the same channel selection the
  // color read does.
  const auto alphaSample =
      ctx.read(textureSampler, finalCoord + FAlphaStartParameters::declare(ctx.ir).AlphaStart);
  // The combine lives in one call: both reads clamp into range, and the color premultiplies by
  // the alpha plane's red channel.
  auto output = RGBAAACombineOp::Emit(ctx.ir, readValue, alphaSample);
  // The paint's input modulation applies once, after the alpha plane has premultiplied the color.
  // Only the store: assigning the result back into 'color' first would make the stored expression
  // read the already-premultiplied rgb and multiply by the alpha plane twice.
  if (ctx.hasInput()) {
    output = MulAlphaOp::Emit(ctx.ir, output, ctx.input());
  }
  ctx.out(output);
}

void TextureEffect::emitYUVTextureCode(EmitArgs& args) const {
  auto& ctx = args.ctx;
  auto yuvTexture = getYUVTexture();
  auto& textureSamplers = *args.textureSamplers;
  auto texCoord = ctx.perspCoord(0);
  // A parent that samples this effect per tap (a blur) supplies the coordinate every read uses.
  const auto overrideCoord = ctx.coordOverride();
  if (overrideCoord.valid()) {
    texCoord = overrideCoord;
  }
  auto subset = Value<Float4>();
  if (needSubset()) {
    subset = FSubsetParameters::declare(ctx.ir).Subset;
  }
  const auto strictSubset =
      SrcRectConstraint::Strict == constraint ? ctx.strictSubset() : Value<Float4>();
  const auto finalCoord = ctx.clampToSubsets(texCoord, strictSubset, subset);
  // The plane samples accumulate into two shared locals created here: the three-channel yuv and
  // the alpha plane. Every plane write and the operator read share these values.
  auto yuvBase = ctx.local<Float3>();
  auto yuvAlpha = ctx.local<Float1>();
  const YUVPlaneReader reader{&ctx, &textureSamplers};
  reader.Record(0, finalCoord, yuvBase, "r", "x");
  if (yuvTexture->yuvFormat() == YUVFormat::I420) {
    reader.Record(1, ctx.clampToSubsets(texCoord, strictSubset, subset), yuvBase, "r", "y");
    reader.Record(2, ctx.clampToSubsets(texCoord, strictSubset, subset), yuvBase, "r", "z");
  } else if (yuvTexture->yuvFormat() == YUVFormat::NV12) {
    reader.Record(1, ctx.clampToSubsets(texCoord, strictSubset, subset), yuvBase, "ra", "yz");
  }
  const auto matrix = FYUVConversionParameters::declare(ctx.ir).Mat3ColorConversion;
  if (alphaStart == Point::Zero()) {
    EmitYUVToRGB(ctx, yuvBase.value(), yuvAlpha.value(), matrix, yuvTexture, false);
    return;
  }
  reader.RecordAlpha(0, finalCoord + FAlphaStartParameters::declare(ctx.ir).AlphaStart, yuvAlpha);
  EmitYUVToRGB(ctx, yuvBase.value(), yuvAlpha.value(), matrix, yuvTexture, true);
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
