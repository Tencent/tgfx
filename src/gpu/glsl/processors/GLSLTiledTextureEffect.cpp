/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. See the License for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "GLSLTiledTextureEffect.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/SamplerState.h"
#include "gpu/ShaderCaps.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/AlphaModulateOp.h"
#include "gpu/ops/MulAlphaOp.h"
#include "gpu/ops/tiled/ClampSubsetOp.h"
#include "gpu/ops/tiled/TiledOps.h"
#include "gpu/processors/TextureEffect.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char SUBSET[] = "Subset";
constexpr char CLAMP[] = "Clamp";
constexpr char DIMENSION[] = "Dimension";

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

Value<Float2> MakeVec2(ProgramIRBuilder* ir, Value<Float1> x, Value<Float1> y) {
  return Value<Float2>::Make(ir, ir->CreateConstruct(SLType::Float2, {x.id(), y.id()}));
}

// A unorm coordinate becomes a pixel coordinate once the texture dimensions are known; a read
// that never normalizes leaves its coordinate alone.
Value<Float2> ScaledByDimensions(ProgramIRBuilder* ir, Value<Float2> coord, ValueID dimensions,
                                 bool hasDimensions) {
  if (!hasDimensions) {
    return coord;
  }
  return Value<Float2>::Make(ir, ir->CreateBinary(IRBinaryOp::Mul, coord.id(), dimensions));
}

// One tap of the tiled read. It goes through the IR sample node, which picks the 2D, rectangle or
// external reader from the sampler value's own type: no other tiled step names a sampler type.
Value<Float4> TiledTap(ProgramIRBuilder* ir, ValueID sampler, Value<Float2> coord) {
  return Value<Float4>::Make(ir, ir->CreateTextureSample(sampler, coord.id(), "tiledTap", 0));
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
  PlacementPtr<FragmentProcessor> processor = allocator->make<GLSLTiledTextureEffect>(
      std::move(proxy), samplerState, args.constraint, matrix, args.sampleArea);
  if (forceAsMask && !isAlphaOnly) {
    processor = FragmentProcessor::MulInputByChildAlpha(allocator, std::move(processor));
  }
  return processor;
}

GLSLTiledTextureEffect::GLSLTiledTextureEffect(std::shared_ptr<TextureProxy> proxy,
                                               const SamplerState& samplerState,
                                               SrcRectConstraint constraint, const Matrix& uvMatrix,
                                               const std::optional<Rect>& subset)
    : TiledTextureEffect(std::move(proxy), samplerState, constraint, uvMatrix, subset) {
}

bool GLSLTiledTextureEffect::ShaderModeRequiresUnormCoord(TiledTextureEffect::ShaderMode mode) {
  switch (mode) {
    case TiledTextureEffect::ShaderMode::None:
    case TiledTextureEffect::ShaderMode::Clamp:
    case TiledTextureEffect::ShaderMode::RepeatNearestNone:
    case TiledTextureEffect::ShaderMode::MirrorRepeat:
      return false;
    case TiledTextureEffect::ShaderMode::RepeatLinearNone:
    case TiledTextureEffect::ShaderMode::RepeatNearestMipmap:
    case TiledTextureEffect::ShaderMode::RepeatLinearMipmap:
    case TiledTextureEffect::ShaderMode::ClampToBorderNearest:
    case TiledTextureEffect::ShaderMode::ClampToBorderLinear:
      return true;
  }
  return false;
}

bool GLSLTiledTextureEffect::ShaderModeUsesSubset(TiledTextureEffect::ShaderMode m) {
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

bool GLSLTiledTextureEffect::ShaderModeUsesClamp(TiledTextureEffect::ShaderMode m) {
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

GLSLTiledTextureEffect::UniformIds GLSLTiledTextureEffect::initUniform(
    EmitArgs& args, const TextureView* textureView, const Sampling& sampling,
    const bool useClamp[2]) const {
  UniformIds ids = {};
  if (ShaderModeUsesSubset(sampling.shaderModeX) || ShaderModeUsesSubset(sampling.shaderModeY)) {
    ids.subset = FragmentUniform(args.irBuilder, SUBSET, SLType::Float4);
  }
  if (useClamp[0] || useClamp[1]) {
    ids.clamp = FragmentUniform(args.irBuilder, CLAMP, SLType::Float4);
  }
  bool unormCoordsRequiredForShaderMode = ShaderModeRequiresUnormCoord(sampling.shaderModeX) ||
                                          ShaderModeRequiresUnormCoord(sampling.shaderModeY);
  bool sampleCoordsMustBeNormalized = textureView->getTexture()->type() != TextureType::Rectangle;
  if (unormCoordsRequiredForShaderMode && sampleCoordsMustBeNormalized) {
    ids.dimensions = FragmentUniform(args.irBuilder, DIMENSION, SLType::Float2);
  }
  return ids;
}

bool GLSLTiledTextureEffect::describeTiledRead(EmitArgs& args, SamplerHandle sampler,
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

/// Uploads one rect uniform (the subset or the clamp) in the texture's coordinate space. The
/// bottom-left origin flip and the unorm normalization both depend on the view, so the view and
/// the dimension-uniform flag travel as parameters instead of captures.
void PushSubsetRect(UniformData* fragmentUniformData, const TextureView* textureView,
                    bool hasDimensionUniform, Rect subset, const std::string& uniformName) {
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
  fragmentUniformData->setData(uniformName, rect);
}

}  // namespace

void GLSLTiledTextureEffect::onSetData(UniformData* /*vertexUniformData*/,
                                       UniformData* fragmentUniformData) const {
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    return;
  }
  Sampling sampling(textureView, samplerState, subset);
  auto hasDimensionUniform = (ShaderModeRequiresUnormCoord(sampling.shaderModeX) ||
                              ShaderModeRequiresUnormCoord(sampling.shaderModeY)) &&
                             textureView->getTexture()->type() != TextureType::Rectangle;
  if (hasDimensionUniform) {
    auto dimensions = textureView->getTextureCoord(1.f, 1.f);
    fragmentUniformData->setData(DIMENSION, std::array<float, 2>{dimensions.x, dimensions.y});
  }
  if (ShaderModeUsesSubset(sampling.shaderModeX) || ShaderModeUsesSubset(sampling.shaderModeY)) {
    PushSubsetRect(fragmentUniformData, textureView, hasDimensionUniform, sampling.shaderSubset,
                   SUBSET);
  }
  if (ShaderModeUsesClamp(sampling.shaderModeX) || ShaderModeUsesClamp(sampling.shaderModeY)) {
    PushSubsetRect(fragmentUniformData, textureView, hasDimensionUniform, sampling.shaderClamp,
                   CLAMP);
  }
}

void GLSLTiledTextureEffect::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    // The view is not ready: the read contributes nothing, but the stage still owes its output a
    // value, or the next link reads a local no statement writes.
    if (args.outputValue != INVALID_VALUE_ID) {
      args.irBuilder->StoreOutput(args.outputValue, zeroColorIR(args.irBuilder));
    }
    return;
  }
  auto texCoordValue = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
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
      const auto swizzleCode =
          ShaderBuilder::ReadSwizzleCode(args.programBuilder->samplerSwizzle(sampler));
      textureValue = args.irBuilder->CreateTextureSample(args.samplerValue(sampler), coordValue,
                                                         args.outputColor, swizzleCode);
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
    const auto subsetValue = ids.subset != INVALID_VALUE_ID ? ids.subset : zeroColorIR(ir);
    const auto clampValue = ids.clamp != INVALID_VALUE_ID ? ids.clamp : zeroColorIR(ir);
    const bool hasDimensions = ids.dimensions != INVALID_VALUE_ID;
    if (args.samplerValue(sampler) != INVALID_VALUE_ID) {
      const auto samplerValue = args.samplerValue(sampler);
      auto strictSubset = INVALID_VALUE_ID;
      if (constraint == SrcRectConstraint::Strict) {
        strictSubset = args.inputSubsetValue;
        if (strictSubset != INVALID_VALUE_ID && hasDimensions) {
          const auto low =
              ir->CreateBinary(IRBinaryOp::Div, ir->CreateSwizzle(strictSubset, "xy"),
                               ids.dimensions);
          const auto high =
              ir->CreateBinary(IRBinaryOp::Div, ir->CreateSwizzle(strictSubset, "zw"),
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
      const auto axisX =
          TiledAxisCoordOp::Emit(ir, Component(ir, inCoord.id(), "x"),
                                 Component(ir, subsetValue, "x"), Component(ir, subsetValue, "z"),
                                 modeX);
      const auto axisY =
          TiledAxisCoordOp::Emit(ir, Component(ir, inCoord.id(), "y"),
                                 Component(ir, subsetValue, "y"), Component(ir, subsetValue, "w"),
                                 modeY);
      auto clampedX = TiledAxisClampOp::Emit(ir, Component(ir, axisX.id(), "x"),
                                             Component(ir, clampValue, "x"),
                                             Component(ir, clampValue, "z"),
                                             useClamp[0] ? 1 : 0);
      auto clampedY = TiledAxisClampOp::Emit(ir, Component(ir, axisY.id(), "x"),
                                             Component(ir, clampValue, "y"),
                                             Component(ir, clampValue, "w"),
                                             useClamp[1] ? 1 : 0);
      auto clamped = MakeVec2(ir, clampedX, clampedY);
      if (strictSubset != INVALID_VALUE_ID) {
        clamped = ClampSubsetOp::Emit(ir, clamped, Value<Float4>::Make(ir, strictSubset));
      }
      const auto scaled = ScaledByDimensions(ir, clamped, ids.dimensions, hasDimensions);
      // The mipmap seam (axis mode 2) reads a second tap at the seam center, clamped like the
      // primary one.
      auto extraX = Component(ir, axisX.id(), "y");
      if (modeX == kAxisModeMipmapSeam) {
        extraX = TiledAxisClampOp::Emit(ir, extraX, Component(ir, clampValue, "x"),
                                        Component(ir, clampValue, "z"), useClamp[0] ? 1 : 0);
      }
      auto extraY = Component(ir, axisY.id(), "y");
      if (modeY == kAxisModeMipmapSeam) {
        extraY = TiledAxisClampOp::Emit(ir, extraY, Component(ir, clampValue, "y"),
                                        Component(ir, clampValue, "w"), useClamp[1] ? 1 : 0);
      }
      const auto weightX = Component(ir, axisX.id(), "z");
      const auto weightY = Component(ir, axisY.id(), "z");
      const auto base = TiledTap(ir, samplerValue, scaled);
      auto color = base.id();
      const auto clampedXValue = Component(ir, clamped.id(), "x");
      const auto clampedYValue = Component(ir, clamped.id(), "y");
      if (modeX == kAxisModeMipmapSeam && modeY == kAxisModeMipmapSeam) {
        const auto tapX =
            ScaledByDimensions(ir, MakeVec2(ir, extraX, clampedYValue), ids.dimensions, hasDimensions);
        const auto tapY =
            ScaledByDimensions(ir, MakeVec2(ir, clampedXValue, extraY), ids.dimensions, hasDimensions);
        const auto tapXY =
            ScaledByDimensions(ir, MakeVec2(ir, extraX, extraY), ids.dimensions, hasDimensions);
        color = TiledBlend4Op::Emit(ir, base, TiledTap(ir, samplerValue, tapX),
                                    TiledTap(ir, samplerValue, tapY),
                                    TiledTap(ir, samplerValue, tapXY), weightX, weightY)
                    .id();
      } else if (modeX == kAxisModeMipmapSeam) {
        const auto tapX =
            ScaledByDimensions(ir, MakeVec2(ir, extraX, clampedYValue), ids.dimensions, hasDimensions);
        color = TiledBlend2Op::Emit(ir, base, TiledTap(ir, samplerValue, tapX), weightX).id();
      } else if (modeY == kAxisModeMipmapSeam) {
        const auto tapY =
            ScaledByDimensions(ir, MakeVec2(ir, clampedXValue, extraY), ids.dimensions, hasDimensions);
        color = TiledBlend2Op::Emit(ir, base, TiledTap(ir, samplerValue, tapY), weightY).id();
      }
      // The seam blend and the linear border read the clamp overshoot.
      const auto errX = Value<Float1>::Make(ir, ir->CreateBinary(IRBinaryOp::Sub,
                                                               Component(ir, axisX.id(), "x").id(),
                                                               clampedXValue.id()));
      const auto errY = Value<Float1>::Make(ir, ir->CreateBinary(IRBinaryOp::Sub,
                                                               Component(ir, axisY.id(), "x").id(),
                                                               clampedYValue.id()));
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
            Value<Float2>::Make(
                ir, ir->CreateConstruct(SLType::Float2, {repeatCoordX, repeatCoordY})),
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
          color = TiledRepeatBlendExternalOp::Emit(ir, Value<TextureExternal>::Make(ir, samplerValue),
                                                  colorValue, scaled, repeatCoord, errX, errY,
                                                  repeatOnX, repeatOnY)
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
        color =
            TiledBorderNearestOp::Emit(ir, Value<Float4>::Make(ir, color),
                                       Value<Float2>::Make(ir, inCoord.id()),
                                       Value<Float4>::Make(ir, subsetValue),
                                       borderNearestX ? 1 : 0, borderNearestY ? 1 : 0)
                .id();
      }
      textureValue = color;
      const auto swizzle = args.programBuilder->samplerSwizzle(sampler);
      if (textureValue != INVALID_VALUE_ID && swizzle != Swizzle::RGBA()) {
        textureValue = ir->CreateSwizzle(textureValue, swizzle.c_str());
      }
    }
  }
  if (textureValue != INVALID_VALUE_ID && args.outputValue != INVALID_VALUE_ID) {
    // A top-level emission has no input value: the text route multiplies by the literal
    // vec4(1.0), so the IR falls back to the same constant instead of skipping the output.
    ValueID inputValue = args.inputValue;
    if (inputValue == INVALID_VALUE_ID) {
      inputValue = ConstantVec4(args.irBuilder, 1.0f);
    }
    const auto color = Value<Float4>::Make(args.irBuilder, textureValue);
    const auto input = Value<Float4>::Make(args.irBuilder, inputValue);
    const auto result = textureProxy->isAlphaOnly()
                            ? AlphaModulateOp::Emit(args.irBuilder, color, input).id()
                            : MulAlphaOp::Emit(args.irBuilder, color, input).id();
    const auto value = args.isCoverage ? args.irBuilder->CreateSwizzle(result, "aaaa") : result;
    args.irBuilder->StoreOutput(args.outputValue, value);
  }
}
}  // namespace tgfx
