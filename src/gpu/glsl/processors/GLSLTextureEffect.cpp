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
#include "gpu/ProgramBuilder.h"
#include <unordered_map>
#include "gpu/glsl/GLSLOperatorEmitter.h"
#include "gpu/ir/ProgramIREmit.h"

namespace tgfx {

namespace {
/// Resolves the coordinate a parent's override names: the IR value the override was recorded
/// under. The name bridge retires when the children become callable functions.
ValueID ResolveCoordOverride(FragmentProcessor::EmitArgs& args, ValueID coordinate) {
  const auto& ir = args.irBuilder->IR();
  if (coordinate >= ir.values.size()) {
    return INVALID_VALUE_ID;
  }
  const auto& name = ir.values[coordinate].debugName;
  return args.irBuilder->InternValue(args.coordFunc(name), SLType::Float2, Precision::High,
                                     IRValueKind::Local);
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
  if (args.coordFunc) {
    texCoordValue = ResolveCoordOverride(args, texCoordValue);
  }
  ValueID subsetValue = INVALID_VALUE_ID;
  if (needSubset()) {
    subsetValue = args.irBuilder->AddOpUniform("Subset", SLType::Float4, ShaderStage::Fragment);
  }
  const ValueID strictSubsetValue =
      SrcRectConstraint::Strict == constraint ? args.inputSubsetValue : INVALID_VALUE_ID;
  if (alphaStart == Point::Zero()) {
    // The clamps are composed before the read, strict first and then the draw subset, the order the
    // text route applied them. The sample itself only ever sees the final coordinate.
    const auto finalCoordValue =
        fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
    bool recorded = false;
    const auto readValue = fragBuilder->readTexture(
        textureSampler, finalCoordValue, &recorded, args.irBuilder,
        args.samplerValue(textureSampler));
    if (args.outputValue != INVALID_VALUE_ID && readValue != INVALID_VALUE_ID) {
      // The text route's epilogue modulates the read through tgfxMulAlpha/tgfxAlphaModulate; the
      // IR must record the same call or the printed body skips the modulation entirely.
      ValueID result = readValue;
      if (args.inputValue != INVALID_VALUE_ID) {
        if (textureProxy->isAlphaOnly()) {
          result = args.irBuilder->CreateCall(OperatorID::AlphaModulate, SLType::Float4,
                                              {readValue, args.inputValue});
        } else {
          result = args.irBuilder->CreateCall(OperatorID::MulAlpha, SLType::Float4,
                                              {readValue, args.inputValue});
        }
      }
      args.irBuilder->StoreOutput(args.outputValue, result);
    }
    return;
  }
  const auto finalCoordValue =
      fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
  bool recorded = false;
  const auto readValue = fragBuilder->readTexture(textureSampler, finalCoordValue, &recorded,
                                                 args.irBuilder,
                                                 args.samplerValue(textureSampler));
  if (alphaStart != Point::Zero()) {
    if (args.outputValue == INVALID_VALUE_ID || readValue == INVALID_VALUE_ID) {
      return;
    }
    const auto alphaStartValue = args.irBuilder->AddOpUniform("AlphaStart", SLType::Float2, ShaderStage::Fragment);
    const auto alphaSampler = args.samplerValue(textureSampler);
    const auto coordValue =
        finalCoordValue != INVALID_VALUE_ID && alphaStartValue != INVALID_VALUE_ID
            ? args.irBuilder->CreateBinary(IRBinaryOp::Add, SLType::Float2, finalCoordValue,
                                           alphaStartValue, "alphaVertexColor")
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
        args.irBuilder->CreateCall(OperatorID::Clamp, SLType::Float4, {colorValue, zero, one});
    // The alpha plane lives in the same texture, so the read names the sampler's own reader and
    // carries the same channel selection the color read does.
    const auto samplerVar = programBuilder->samplerVariable(textureSampler);
    const auto alphaSwizzleCode =
        samplerVar.type() == SLType::Texture2DSampler
            ? ShaderBuilder::ReadSwizzleCode(programBuilder->samplerSwizzle(textureSampler))
            : -1;
    const auto alphaSample =
        args.irBuilder->CreateTextureSample(alphaSampler, coordValue, SLType::Float4, "alphaRead",
                                           samplerVar.type(), alphaSwizzleCode);
    args.irBuilder->Assign({alphaValue, ""}, alphaSample);
    const auto clampedAlpha =
        args.irBuilder->CreateCall(OperatorID::Clamp, SLType::Float4, {alphaValue, zero, one});
    args.irBuilder->Assign({colorValue, ""}, clampedColor);
    args.irBuilder->Assign({alphaValue, ""}, clampedAlpha);
    const auto alphaR = args.irBuilder->CreateSwizzle(alphaValue, SLType::Float, "r");
    const auto colorRgb = args.irBuilder->CreateSwizzle(colorValue, SLType::Float3, "rgb");
    const auto premultiplied =
        args.irBuilder->CreateBinary(IRBinaryOp::Mul, SLType::Float3, colorRgb, alphaR);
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
      output = args.irBuilder->CreateCall(OperatorID::MulAlpha, SLType::Float4,
                                          {result, args.inputValue});
      if (output == INVALID_VALUE_ID) {
        args.irBuilder->MarkFailed("the input modulation of the RGBAAA color could not be recorded");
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
    subsetValue = args.irBuilder->AddOpUniform("Subset", SLType::Float4, ShaderStage::Fragment);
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
  auto recordSample = [&](size_t samplerIndex, ValueID coordinate, ValueID base,
                          const std::string& swizzle, const std::string& field, SLType type) {
    const auto sampler = args.samplerValue(textureSamplers[samplerIndex]);
    if (sampler == INVALID_VALUE_ID || coordinate == INVALID_VALUE_ID) {
      return;
    }
    // The plane readers follow the sampler the install walk registered and carry its read swizzle
    // like every other lookup: the RG_88 chroma plane needs it for the following .ra to mean (U, V).
    const auto samplerType =
        programBuilder->samplerVariable(textureSamplers[samplerIndex]).type();
    const auto swizzleCode =
        samplerType == SLType::Texture2DSampler
            ? ShaderBuilder::ReadSwizzleCode(
                  programBuilder->samplerSwizzle(textureSamplers[samplerIndex]))
            : -1;
    const auto sample = args.irBuilder->CreateTextureSample(sampler, coordinate, SLType::Float4, {},
                                                           samplerType, swizzleCode);
    const auto channel = args.irBuilder->CreateSwizzle(sample, type, swizzle);
    args.irBuilder->Assign({base, field}, channel);
  };
  recordSample(0, finalCoordValue, yuvBase, "r", "x", SLType::Float);
  if (yuvTexture->yuvFormat() == YUVFormat::I420) {
    auto chromaCoord = fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
    recordSample(1, chromaCoord, yuvBase, "r", "y", SLType::Float);
    chromaCoord = fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
    recordSample(2, chromaCoord, yuvBase, "r", "z", SLType::Float);
  } else if (yuvTexture->yuvFormat() == YUVFormat::NV12) {
    auto chromaCoord = fragBuilder->clampToSubsets(texCoordValue, strictSubsetValue, subsetValue);
    recordSample(1, chromaCoord, yuvBase, "ra", "yz", SLType::Float2);
  }
  const auto mat3Uniform = args.irBuilder->AddOpUniform("Mat3ColorConversion", SLType::Float3x3, ShaderStage::Fragment);
  const std::string limitedRange =
      std::to_string(IsLimitedYUVColorRange(yuvTexture->yuvColorSpace()) ? 1 : 0);
  auto emitYUVCall = [&](bool hasAlpha, std::string* expression) -> bool {
    if (args.outputValue == INVALID_VALUE_ID) {
      return false;
    }
    const auto yuvValue = yuvBase;
    const auto matrixValue = mat3Uniform;
    const auto limitedRangeValue = args.irBuilder->CreateIntConstant(
        IsLimitedYUVColorRange(yuvTexture->yuvColorSpace()) ? 1 : 0);
    const auto hasAlphaValue = args.irBuilder->CreateIntConstant(hasAlpha ? 1 : 0);
    const auto alphaValue = hasAlpha ? yuvAlpha : args.irBuilder->CreateConstant(1.0f);
    const auto result = args.irBuilder->CreateCall(
        OperatorID::YUVToRGB, SLType::Float4,
        {yuvValue, matrixValue, limitedRangeValue, hasAlphaValue, alphaValue});
    if (result == INVALID_VALUE_ID) {
      args.irBuilder->MarkFailed("the YUV operator could not be recorded");
      return false;
    }
    // The paint's input modulation applies once, after the conversion has produced its color.
    auto output = result;
    if (args.inputValue != INVALID_VALUE_ID) {
      output = args.irBuilder->CreateCall(OperatorID::MulAlpha, SLType::Float4,
                                          {result, args.inputValue});
      if (output == INVALID_VALUE_ID) {
        args.irBuilder->MarkFailed("the input modulation of the YUV color could not be recorded");
        return false;
      }
    }
    args.irBuilder->StoreOutput(args.outputValue, output);
    std::string error = {};
    if (!GLSLOperatorEmitter::EmitCall(args.irBuilder->IR(), result, expression, &error)) {
      args.irBuilder->MarkFailed(error);
      return false;
    }
    return true;
  };
  if (alphaStart == Point::Zero()) {
    std::string expression = {};
    if (!emitYUVCall(false, &expression)) {
      return;
    }
  } else {
    std::string alphaVertexColor = "alphaVertexColor";
    {

      // The text route spells the offset coordinate as an alias; the IR needs the defining
      // binary, or the alpha sample below references a name nothing declares.
      const auto alphaStartValue =
          args.irBuilder->AddOpUniform("AlphaStart", SLType::Float2, ShaderStage::Fragment);
      if (alphaStartValue == INVALID_VALUE_ID || finalCoordValue == INVALID_VALUE_ID) {
        args.irBuilder->MarkFailed("the alpha texture coordinate could not be recorded");
        return;
      }
      const auto alphaCoordValue =
          args.irBuilder->CreateBinary(IRBinaryOp::Add, SLType::Float2, finalCoordValue,
                                       alphaStartValue, alphaVertexColor);
      recordSample(0, alphaCoordValue, yuvAlpha, "r", "", SLType::Float);
    }
    std::string expression = {};
    if (!emitYUVCall(true, &expression)) {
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
    fragmentUniformData->setData("AlphaStart", std::array<float, 2>{alphaStartValue.x, alphaStartValue.y});
  }
  auto yuvTexture = getYUVTexture();
  if (yuvTexture) {
    switch (yuvTexture->yuvColorSpace()) {
      case YUVColorSpace::BT601_LIMITED: {
        fragmentUniformData->setData("Mat3ColorConversion", AlignMat3(ColorConversion601LimitRange));
      } break;
      case YUVColorSpace::BT601_FULL:
        fragmentUniformData->setData("Mat3ColorConversion", AlignMat3(ColorConversion601FullRange));
        break;
      case YUVColorSpace::BT709_LIMITED:
        fragmentUniformData->setData("Mat3ColorConversion", AlignMat3(ColorConversion709LimitRange));
        break;
      case YUVColorSpace::BT709_FULL:
        fragmentUniformData->setData("Mat3ColorConversion", AlignMat3(ColorConversion709FullRange));
        break;
      case YUVColorSpace::BT2020_LIMITED:
        fragmentUniformData->setData("Mat3ColorConversion", AlignMat3(ColorConversion2020LimitRange));
        break;
      case YUVColorSpace::BT2020_FULL:
        fragmentUniformData->setData("Mat3ColorConversion", AlignMat3(ColorConversion2020FullRange));
        break;
      case YUVColorSpace::JPEG_FULL:
        fragmentUniformData->setData("Mat3ColorConversion", AlignMat3(ColorConversionJPEGFullRange));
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
    fragmentUniformData->setData("Subset", std::array<float, 4>{rect[0], rect[1], rect[2], rect[3]});
  }
}
}  // namespace tgfx
