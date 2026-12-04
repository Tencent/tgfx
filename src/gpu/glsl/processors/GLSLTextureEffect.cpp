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

#include "GLSLTextureEffect.h"
#include <unordered_map>
#include "gpu/ProgramBuilder.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/AlphaModulateOp.h"
#include "gpu/ops/MulAlphaOp.h"
#include "gpu/ops/YUVToRGBOp.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char SUBSET[] = "Subset";
constexpr char ALPHA_START[] = "AlphaStart";
constexpr char MAT3_COLOR_CONVERSION[] = "Mat3ColorConversion";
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
    const auto samplerType = programBuilder->samplerVariable(handle).type();
    const auto swizzleCode =
        samplerType == SLType::Texture2DSampler
            ? ShaderBuilder::ReadSwizzleCode(programBuilder->samplerSwizzle(handle))
            : -1;
    const auto sample = args->irBuilder->CreateTextureSample(sampler, coordinate, {}, swizzleCode);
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
static std::array<float, 12> AlignMat3(const float* mat3) {
  // clang-format off
  return {
    mat3[0], mat3[1], mat3[2], 0.0f,
    mat3[3], mat3[4], mat3[5], 0.0f,
    mat3[6], mat3[7], mat3[8], 0.0f
  };
  // clang-format on
}

static constexpr float ColorConversion601LimitRange[] = {
    1.164384f, 1.164384f, 1.164384f, 0.0f, -0.391762f, 2.017232f, 1.596027f, -0.812968f, 0.0f,
};

static constexpr float ColorConversion601FullRange[] = {
    1.0f, 1.0f, 1.0f, 0.0f, -0.344136f, 1.772f, 1.402f, -0.714136f, 0.0f,
};

static constexpr float ColorConversion709LimitRange[] = {
    1.164384f, 1.164384f, 1.164384f, 0.0f, -0.213249f, 2.112402f, 1.792741f, -0.532909f, 0.0f,
};

static constexpr float ColorConversion709FullRange[] = {
    1.0f, 1.0f, 1.0f, 0.0f, -0.187324f, 1.8556f, 1.5748f, -0.468124f, 0.0f,
};

static constexpr float ColorConversion2020LimitRange[] = {
    1.164384f, 1.164384f, 1.164384f, 0.0f, -0.187326f, 2.141772f, 1.678674f, -0.650424f, 0.0f,
};

static constexpr float ColorConversion2020FullRange[] = {
    1.0f, 1.0f, 1.0f, 0.0f, -0.164553f, 1.8814f, 1.4746f, -0.571353f, 0.0f,
};

static constexpr float ColorConversionJPEGFullRange[] = {
    1.0f, 1.0f, 1.0f, 0.0f, -0.344136f, 1.772000f, 1.402f, -0.714136f, 0.0f,
};

PlacementPtr<FragmentProcessor> TextureEffect::MakeRGBAAA(BlockAllocator* allocator,
                                                          std::shared_ptr<TextureProxy> proxy,
                                                          const SamplingArgs& args,
                                                          const Point& alphaStart,
                                                          const Matrix* uvMatrix) {
  if (proxy == nullptr) {
    return nullptr;
  }
  auto matrix = uvMatrix ? *uvMatrix : Matrix::I();
  return allocator->make<GLSLTextureEffect>(std::move(proxy), alphaStart, args.sampling,
                                            args.constraint, matrix, args.sampleArea);
}

GLSLTextureEffect::GLSLTextureEffect(std::shared_ptr<TextureProxy> proxy, const Point& alphaStart,
                                     const SamplingOptions& sampling, SrcRectConstraint constraint,
                                     const Matrix& uvMatrix, const std::optional<Rect>& subset)
    : TextureEffect(std::move(proxy), sampling, constraint, alphaStart, uvMatrix, subset) {
}

void GLSLTextureEffect::emitCode(EmitArgs& args) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    // emit a transparent color as the output color.
    if (args.outputValue != INVALID_VALUE_ID) {
      const auto transparent = zeroColorIR(args.irBuilder);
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

void GLSLTextureEffect::emitDefaultTextureCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto programBuilder = args.programBuilder;
  if (args.textureSamplers == nullptr || args.textureSamplers->count() == 0) {
    // The sampler the processor declares was not registered by the install walk: the tree and
    // the registration disagree, so emit a transparent pixel and report the offending processor
    // instead of dereferencing a missing sampler handle.
    LOGE("GLSLTextureEffect: no sampler registered for %s (view=%p); the draw renders transparent",
         name().c_str(), static_cast<const void*>(getTextureView()));
    return;
  }
  auto& textureSampler = (*args.textureSamplers)[0];
  auto texCoordValue = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  if (args.coordinateOverride != INVALID_VALUE_ID) {
    texCoordValue = args.coordinateOverride;
  }
  ValueID subsetValue = INVALID_VALUE_ID;
  if (needSubset()) {
    subsetValue = FragmentUniform(args.irBuilder, SUBSET, SLType::Float4);
  }
  const ValueID strictSubsetValue =
      SrcRectConstraint::Strict == constraint ? args.inputSubsetValue : INVALID_VALUE_ID;
  if (alphaStart == Point::Zero()) {
    // The clamps are composed before the read, strict first and then the draw subset, the order the
    // text route applied them. The sample itself only ever sees the final coordinate.
    const auto finalCoordValue =
        fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
    bool recorded = false;
    const auto readValue =
        fragBuilder->readTexture(textureSampler, finalCoordValue, &recorded, args.irBuilder,
                                 args.samplerValue(textureSampler));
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
      fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
  bool recorded = false;
  const auto readValue =
      fragBuilder->readTexture(textureSampler, finalCoordValue, &recorded, args.irBuilder,
                               args.samplerValue(textureSampler));
  if (alphaStart != Point::Zero()) {
    if (args.outputValue == INVALID_VALUE_ID || readValue == INVALID_VALUE_ID) {
      args.irBuilder->ReportMissing("output value");
      return;
    }
    const auto alphaStartValue = FragmentUniform(args.irBuilder, ALPHA_START, SLType::Float2);
    const auto alphaSampler = args.samplerValue(textureSampler);
    const auto coordValue =
        finalCoordValue != INVALID_VALUE_ID && alphaStartValue != INVALID_VALUE_ID
            ? args.irBuilder->CreateBinary(IRBinaryOp::Add, finalCoordValue, alphaStartValue,
                                           "alphaVertexColor")
            : INVALID_VALUE_ID;
    const auto colorValue =
        args.irBuilder->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "color");
    if (alphaSampler == INVALID_VALUE_ID || coordValue == INVALID_VALUE_ID) {
      args.irBuilder->MarkFailed("the alpha texture coordinate could not be recorded");
      return;
    }
    args.irBuilder->Assign({colorValue, ""}, readValue);
    const auto alphaValue =
        args.irBuilder->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local, "alpha");
    const auto zero = args.irBuilder->CreateConstant(0.0f);
    const auto one = args.irBuilder->CreateConstant(1.0f);
    const auto clampedColor =
        args.irBuilder->CreateTernary(IRTernaryOp::Clamp, colorValue, zero, one);
    // The alpha plane lives in the same texture, so the read names the sampler's own reader and
    // carries the same channel selection the color read does.
    const auto samplerVar = programBuilder->samplerVariable(textureSampler);
    const auto alphaSwizzleCode =
        samplerVar.type() == SLType::Texture2DSampler
            ? ShaderBuilder::ReadSwizzleCode(programBuilder->samplerSwizzle(textureSampler))
            : -1;
    const auto alphaSample = args.irBuilder->CreateTextureSample(alphaSampler, coordValue,
                                                                 "alphaRead", alphaSwizzleCode);
    args.irBuilder->Assign({alphaValue, ""}, alphaSample);
    const auto clampedAlpha =
        args.irBuilder->CreateTernary(IRTernaryOp::Clamp, alphaValue, zero, one);
    args.irBuilder->Assign({colorValue, ""}, clampedColor);
    args.irBuilder->Assign({alphaValue, ""}, clampedAlpha);
    const auto alphaR = args.irBuilder->CreateSwizzle(alphaValue, "r");
    const auto colorRgb = args.irBuilder->CreateSwizzle(colorValue, "rgb");
    const auto premultiplied = Mul(args.irBuilder, colorRgb, alphaR);
    const auto result = args.irBuilder->CreateConstruct(SLType::Float4, {premultiplied, alphaR});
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

void GLSLTextureEffect::emitYUVTextureCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto programBuilder = args.programBuilder;
  auto yuvTexture = getYUVTexture();
  auto& textureSamplers = *args.textureSamplers;
  const auto texCoordValue = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  ValueID subsetValue = INVALID_VALUE_ID;
  if (needSubset()) {
    subsetValue = FragmentUniform(args.irBuilder, SUBSET, SLType::Float4);
  }
  const ValueID strictSubsetValue =
      SrcRectConstraint::Strict == constraint ? args.inputSubsetValue : INVALID_VALUE_ID;
  const auto finalCoordValue =
      fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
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
    auto chromaCoord = fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
    reader.Record(1, chromaCoord, yuvBase, "r", "y");
    chromaCoord = fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
    reader.Record(2, chromaCoord, yuvBase, "r", "z");
  } else if (yuvTexture->yuvFormat() == YUVFormat::NV12) {
    auto chromaCoord = fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
    reader.Record(1, chromaCoord, yuvBase, "ra", "yz");
  }
  const auto mat3Uniform = FragmentUniform(args.irBuilder, MAT3_COLOR_CONVERSION, SLType::Float3x3);
  if (alphaStart == Point::Zero()) {
    if (!EmitYUVToRGB(args, yuvBase, yuvAlpha, mat3Uniform, yuvTexture, false)) {
      return;
    }
  } else {
    std::string alphaVertexColor = "alphaVertexColor";
    {

      // The text route spells the offset coordinate as an alias; the IR needs the defining
      // binary, or the alpha sample below references a name nothing declares.
      const auto alphaStartValue = FragmentUniform(args.irBuilder, ALPHA_START, SLType::Float2);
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

void GLSLTextureEffect::onSetData(UniformData* /*vertexUniformData*/,
                                  UniformData* fragmentUniformData) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return;
  }
  if (alphaStart != Point::Zero()) {
    auto alphaStartValue = textureView->getTextureCoord(alphaStart.x, alphaStart.y);
    fragmentUniformData->setData(ALPHA_START,
                                 std::array<float, 2>{alphaStartValue.x, alphaStartValue.y});
  }
  auto yuvTexture = getYUVTexture();
  if (yuvTexture) {
    switch (yuvTexture->yuvColorSpace()) {
      case YUVColorSpace::BT601_LIMITED: {
        fragmentUniformData->setData(MAT3_COLOR_CONVERSION,
                                     AlignMat3(ColorConversion601LimitRange));
      } break;
      case YUVColorSpace::BT601_FULL:
        fragmentUniformData->setData(MAT3_COLOR_CONVERSION, AlignMat3(ColorConversion601FullRange));
        break;
      case YUVColorSpace::BT709_LIMITED:
        fragmentUniformData->setData(MAT3_COLOR_CONVERSION,
                                     AlignMat3(ColorConversion709LimitRange));
        break;
      case YUVColorSpace::BT709_FULL:
        fragmentUniformData->setData(MAT3_COLOR_CONVERSION, AlignMat3(ColorConversion709FullRange));
        break;
      case YUVColorSpace::BT2020_LIMITED:
        fragmentUniformData->setData(MAT3_COLOR_CONVERSION,
                                     AlignMat3(ColorConversion2020LimitRange));
        break;
      case YUVColorSpace::BT2020_FULL:
        fragmentUniformData->setData(MAT3_COLOR_CONVERSION,
                                     AlignMat3(ColorConversion2020FullRange));
        break;
      case YUVColorSpace::JPEG_FULL:
        fragmentUniformData->setData(MAT3_COLOR_CONVERSION,
                                     AlignMat3(ColorConversionJPEGFullRange));
        break;
      default:
        break;
    }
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
    fragmentUniformData->setData(SUBSET,
                                 std::array<float, 4>{rect[0], rect[1], rect[2], rect[3]});
  }
}
}  // namespace tgfx
