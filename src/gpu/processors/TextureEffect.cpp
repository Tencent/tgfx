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
  FragmentProcessor::EmitArgs* args = nullptr;
  const FragmentProcessor::TextureSamplers* textureSamplers = nullptr;
  const ProgramBuilder* programBuilder = nullptr;

  void Record(size_t samplerIndex, ValueID coordinate, ValueID base, const char* swizzle,
              const char* field) const {
    const auto handle = (*textureSamplers)[samplerIndex];
    const auto sampler = args->samplerValue(handle);
    if (sampler == INVALID_VALUE_ID || coordinate == INVALID_VALUE_ID) {
      args->irBuilder->ReportMissing("sampler");
      return;
    }
    auto sample = args->irBuilder->CreateTextureSample(sampler, coordinate);
    sample = ApplyReadSwizzle(args->irBuilder, sample, programBuilder->samplerSwizzle(handle));
    const auto channel = args->irBuilder->CreateSwizzle(sample, swizzle);
    args->irBuilder->Assign({base, field}, channel);
  }
};

/// The YUV conversion tail: the operator call, the input modulation and the output store. The text
/// expression the old route printed here was never read, so only the IR remains.
bool EmitYUVToRGB(FragmentProcessor::EmitArgs& args, ValueID yuvBase, ValueID yuvAlpha,
                  ValueID matrixUniform, const YUVTextureView* yuvTexture, bool hasAlpha) {
  if (args.outputValue == INVALID_VALUE_ID) {
    return false;
  }
  const int limitedRange = IsLimitedYUVColorRange(yuvTexture->yuvColorSpace()) ? 1 : 0;
  const auto alphaValue =
      hasAlpha ? Value<Float1>::Make(args.irBuilder, yuvAlpha) : Float(args.irBuilder, 1.0f);
  const auto result = YUVToRGBOp::Emit(args.irBuilder, Value<Float3>::Make(args.irBuilder, yuvBase),
                                       Value<Float3x3>::Make(args.irBuilder, matrixUniform),
                                       limitedRange, hasAlpha ? 1 : 0, alphaValue)
                          .id();
  if (result == INVALID_VALUE_ID) {
    args.irBuilder->MarkFailed("the YUV operator could not be recorded");
    return false;
  }
  // The paint's input modulation applies once, after the conversion has produced its color.
  auto output = result;
  if (args.inputValue != INVALID_VALUE_ID) {
    output = MulAlphaOp::Emit(args.irBuilder, Value<Float4>::Make(args.irBuilder, result),
                              Value<Float4>::Make(args.irBuilder, args.inputValue))
                 .id();
    if (output == INVALID_VALUE_ID) {
      args.irBuilder->MarkFailed("the input modulation of the YUV color could not be recorded");
      return false;
    }
  }
  args.irBuilder->StoreOutput(args.outputValue, output);
  return true;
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
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    // emit a transparent color as the output color.
    if (args.outputValue != INVALID_VALUE_ID) {
      const auto transparent = ZeroColorIR(args.irBuilder);
      if (transparent != INVALID_VALUE_ID) {
        args.irBuilder->StoreOutput(args.outputValue, transparent);
      }
    }
    return;
  }
  if (textureView->isYUV()) {
    emitYUVTextureCode(args);
  } else {
    emitDefaultTextureCode(args);
  }
}

void TextureEffect::emitDefaultTextureCode(EmitArgs& args) const {
  auto programBuilder = args.programBuilder;
  if (args.textureSamplers == nullptr || args.textureSamplers->count() == 0) {
    // The sampler the processor declares was not registered by the install walk: the tree and
    // the registration disagree, so emit a transparent pixel and report the offending processor
    // instead of dereferencing a missing sampler handle.
    LOGE("TextureEffect: no sampler registered for %s (view=%p); the draw renders transparent",
         name().c_str(), static_cast<const void*>(getTextureView()));
    return;
  }
  auto& textureSampler = (*args.textureSamplers)[0];
  auto texCoordValue = EmitPerspCoordIR(args.irBuilder, (*args.transformedCoords)[0]);
  if (args.coordinateOverride != INVALID_VALUE_ID) {
    texCoordValue = args.coordinateOverride;
  }
  ValueID subsetValue = INVALID_VALUE_ID;
  if (needSubset()) {
    subsetValue = FSubsetParameters::declare(args.irBuilder).Subset.id();
  }
  const ValueID strictSubsetValue =
      SrcRectConstraint::Strict == constraint ? args.inputSubsetValue : INVALID_VALUE_ID;
  if (alphaStart == Point::Zero()) {
    // The clamps are composed before the read, strict first and then the draw subset, the order the
    // text route applied them. The sample itself only ever sees the final coordinate.
    const auto finalCoordValue =
        ClampToSubsetsIR(args.irBuilder, texCoordValue, strictSubsetValue, subsetValue);
    bool recorded = false;
    const auto readValue =
        ApplyReadSwizzle(args.irBuilder,
                         ReadTextureIR(args.irBuilder, finalCoordValue,
                                       args.samplerValue(textureSampler), &recorded),
                         args.programBuilder->samplerSwizzle(textureSampler));
    if (args.outputValue != INVALID_VALUE_ID && readValue != INVALID_VALUE_ID) {
      // The text route's epilogue modulates the read through tgfxMulAlpha/tgfxAlphaModulate; the
      // IR must record the same call or the printed body skips the modulation entirely.
      ValueID result = readValue;
      if (args.inputValue != INVALID_VALUE_ID) {
        const auto read = Value<Float4>::Make(args.irBuilder, readValue);
        const auto input = Value<Float4>::Make(args.irBuilder, args.inputValue);
        result = textureProxy->isAlphaOnly()
                     ? AlphaModulateOp::Emit(args.irBuilder, read, input).id()
                     : MulAlphaOp::Emit(args.irBuilder, read, input).id();
      }
      args.irBuilder->StoreOutput(args.outputValue, result);
    }
    return;
  }
  const auto finalCoordValue =
      ClampToSubsetsIR(args.irBuilder, texCoordValue, strictSubsetValue, subsetValue);
  bool recorded = false;
  const auto readValue = ApplyReadSwizzle(
      args.irBuilder,
      ReadTextureIR(args.irBuilder, finalCoordValue, args.samplerValue(textureSampler), &recorded),
      args.programBuilder->samplerSwizzle(textureSampler));
  if (alphaStart != Point::Zero()) {
    if (args.outputValue == INVALID_VALUE_ID || readValue == INVALID_VALUE_ID) {
      args.irBuilder->ReportMissing("output value");
      return;
    }
    const auto alphaStartValue = FAlphaStartParameters::declare(args.irBuilder).AlphaStart.id();
    const auto alphaSampler = args.samplerValue(textureSampler);
    const auto coordValue =
        finalCoordValue != INVALID_VALUE_ID && alphaStartValue != INVALID_VALUE_ID
            ? args.irBuilder->CreateBinary(IRBinaryOp::Add, finalCoordValue, alphaStartValue,
                                           "alphaVertexColor")
            : INVALID_VALUE_ID;
    if (alphaSampler == INVALID_VALUE_ID || coordValue == INVALID_VALUE_ID) {
      args.irBuilder->MarkFailed("the alpha texture coordinate could not be recorded");
      return;
    }
    // The alpha plane lives in the same texture, so the read carries the same channel selection the
    // color read does.
    const auto alphaSample = ApplyReadSwizzle(
        args.irBuilder, args.irBuilder->CreateTextureSample(alphaSampler, coordValue, "alphaRead"),
        programBuilder->samplerSwizzle(textureSampler));
    // The combine lives in one call: both reads clamp into range, and the color premultiplies by
    // the alpha plane's red channel.
    const auto result =
        RGBAAACombineOp::Emit(args.irBuilder, Value<Float4>::Make(args.irBuilder, readValue),
                              Value<Float4>::Make(args.irBuilder, alphaSample))
            .id();
    if (result == INVALID_VALUE_ID) {
      args.irBuilder->MarkFailed("the alpha modulation could not be recorded");
      return;
    }
    // The paint's input modulation applies once, after the alpha plane has premultiplied the color.
    // Only the store: assigning the result back into 'color' first would make the stored expression
    // read the already-premultiplied rgb and multiply by the alpha plane twice.
    auto output = result;
    if (args.inputValue != INVALID_VALUE_ID) {
      output = MulAlphaOp::Emit(args.irBuilder, Value<Float4>::Make(args.irBuilder, result),
                                Value<Float4>::Make(args.irBuilder, args.inputValue))
                   .id();
      if (output == INVALID_VALUE_ID) {
        args.irBuilder->MarkFailed(
            "the input modulation of the RGBAAA color could not be recorded");
        return;
      }
    }
    args.irBuilder->StoreOutput(args.outputValue, output);
  }
}

void TextureEffect::emitYUVTextureCode(EmitArgs& args) const {
  auto programBuilder = args.programBuilder;
  auto yuvTexture = getYUVTexture();
  auto& textureSamplers = *args.textureSamplers;
  auto texCoordValue = EmitPerspCoordIR(args.irBuilder, (*args.transformedCoords)[0]);
  // A parent that samples this effect per tap (a blur) supplies the coordinate every read uses.
  if (args.coordinateOverride != INVALID_VALUE_ID) {
    texCoordValue = args.coordinateOverride;
  }
  ValueID subsetValue = INVALID_VALUE_ID;
  if (needSubset()) {
    subsetValue = FSubsetParameters::declare(args.irBuilder).Subset.id();
  }
  const ValueID strictSubsetValue =
      SrcRectConstraint::Strict == constraint ? args.inputSubsetValue : INVALID_VALUE_ID;
  const auto finalCoordValue =
      ClampToSubsetsIR(args.irBuilder, texCoordValue, strictSubsetValue, subsetValue);
  // The plane samples accumulate into two shared locals created here: the three-channel yuv and
  // the alpha plane. Every plane write and the operator read share these values, so the names
  // stay printing labels only.
  const auto yuvBase =
      args.irBuilder->CreateValue(SLType::Float3, Precision::High, IRValueKind::Local, "yuv");
  const auto yuvAlpha =
      args.irBuilder->CreateValue(SLType::Float, Precision::High, IRValueKind::Local, "yuv_a");
  const YUVPlaneReader reader{&args, &textureSamplers, programBuilder};
  reader.Record(0, finalCoordValue, yuvBase, "r", "x");
  if (yuvTexture->yuvFormat() == YUVFormat::I420) {
    auto chromaCoord =
        ClampToSubsetsIR(args.irBuilder, texCoordValue, strictSubsetValue, subsetValue);
    reader.Record(1, chromaCoord, yuvBase, "r", "y");
    chromaCoord = ClampToSubsetsIR(args.irBuilder, texCoordValue, strictSubsetValue, subsetValue);
    reader.Record(2, chromaCoord, yuvBase, "r", "z");
  } else if (yuvTexture->yuvFormat() == YUVFormat::NV12) {
    auto chromaCoord =
        ClampToSubsetsIR(args.irBuilder, texCoordValue, strictSubsetValue, subsetValue);
    reader.Record(1, chromaCoord, yuvBase, "ra", "yz");
  }
  const auto mat3Uniform =
      FYUVConversionParameters::declare(args.irBuilder).Mat3ColorConversion.id();
  if (alphaStart == Point::Zero()) {
    if (!EmitYUVToRGB(args, yuvBase, yuvAlpha, mat3Uniform, yuvTexture, false)) {
      return;
    }
  } else {
    std::string alphaVertexColor = "alphaVertexColor";
    {

      // The text route spells the offset coordinate as an alias; the IR needs the defining
      // binary, or the alpha sample below references a name nothing declares.
      const auto alphaStartValue = FAlphaStartParameters::declare(args.irBuilder).AlphaStart.id();
      if (alphaStartValue == INVALID_VALUE_ID || finalCoordValue == INVALID_VALUE_ID) {
        args.irBuilder->MarkFailed("the alpha texture coordinate could not be recorded");
        return;
      }
      const auto alphaCoordValue = args.irBuilder->CreateBinary(IRBinaryOp::Add, finalCoordValue,
                                                                alphaStartValue, alphaVertexColor);
      reader.Record(0, alphaCoordValue, yuvAlpha, "r", "");
    }
    if (!EmitYUVToRGB(args, yuvBase, yuvAlpha, mat3Uniform, yuvTexture, true)) {
      return;
    }
  }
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
