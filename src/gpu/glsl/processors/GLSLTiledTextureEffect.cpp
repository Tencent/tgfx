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

#include "GLSLTiledTextureEffect.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/SamplerState.h"
#include "gpu/ShaderCaps.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ops/AlphaModulateOp.h"
#include "gpu/ops/MulAlphaOp.h"
#include "gpu/ops/tiled/TiledOps.h"
#include "gpu/processors/TextureEffect.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char SUBSET[] = "Subset";
constexpr char CLAMP[] = "Clamp";
constexpr char DIMENSION[] = "Dimension";
}  // namespace


namespace {
// The per-axis mode the shared sampler receives: 0 none/clamp/border, 1 repeat, 2 mipmap seam,
// 3 mirror.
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

/// One component of a typed vector as a scalar handle.
Value<Float1> Scalar(const Value<Float2>& value, const char* component) {
  return Value<Float1>::Make(value.builder(),
                             value.builder()->CreateSwizzle(value.id(), component));
}

Value<Float1> Scalar(const Value<Float4>& value, const char* component) {
  return Value<Float1>::Make(value.builder(),
                             value.builder()->CreateSwizzle(value.id(), component));
}

/// A vec2 built from two scalar handles.
Value<Float2> Vec2(ProgramIRBuilder* ir, const Value<Float1>& x, const Value<Float1>& y) {
  return Value<Float2>::Make(ir, ir->CreateConstruct(SLType::Float2, {x.id(), y.id()}));
}

/// The unorm normalization: a missing dimension uniform leaves the coordinate unscaled.
Value<Float2> ScaleCoord(const Value<Float2>& coord, const Value<Float2>& dimensions) {
  if (dimensions.id() == INVALID_VALUE_ID) {
    return coord;
  }
  return coord * dimensions;
}

/// The per-axis subset clamp through the shared operator.
Value<Float1> AxisClamp(ProgramIRBuilder* ir, const Value<Float1>& coord,
                        const Value<Float4>& clampRect, const char* low, const char* high,
                        bool on) {
  return TiledAxisClampOp::Emit(ir, coord, Scalar(clampRect, low), Scalar(clampRect, high),
                                on ? 1 : 0);
}  /// The rect and 2D variants differ only in the sampler type; the caller picks by `rectSampler`.
/// The unused typed handle is built unchecked and never emitted, so no type check fires for it.
Value<Float4> EmitTiledSample1(ProgramIRBuilder* ir, bool rect, ValueID samplerValue,
                               const Value<Float2>& coord) {
  if (rect) {
    return TiledSample1RectOp::Emit(ir, Value<Texture2DRect>::Unchecked(ir, samplerValue), coord);
  }
  return TiledSample1Op::Emit(ir, Value<Texture2D>::Unchecked(ir, samplerValue), coord);
}

Value<Float4> EmitTiledSample2(ProgramIRBuilder* ir, bool rect, ValueID samplerValue,
                               const Value<Float2>& coord0, const Value<Float2>& coord1,
                               const Value<Float1>& weight) {
  if (rect) {
    return TiledSample2RectOp::Emit(ir, Value<Texture2DRect>::Unchecked(ir, samplerValue), coord0,
                                    coord1, weight);
  }
  return TiledSample2Op::Emit(ir, Value<Texture2D>::Unchecked(ir, samplerValue), coord0, coord1,
                              weight);
}

Value<Float4> EmitTiledSample4(ProgramIRBuilder* ir, bool rect, ValueID samplerValue,
                               const Value<Float2>& coord00, const Value<Float2>& coord10,
                               const Value<Float2>& coord01, const Value<Float2>& coord11,
                               const Value<Float1>& weightX, const Value<Float1>& weightY) {
  if (rect) {
    return TiledSample4RectOp::Emit(ir, Value<Texture2DRect>::Unchecked(ir, samplerValue), coord00,
                                    coord10, coord01, coord11, weightX, weightY);
  }
  return TiledSample4Op::Emit(ir, Value<Texture2D>::Unchecked(ir, samplerValue), coord00, coord10,
                              coord01, coord11, weightX, weightY);
}

Value<Float4> EmitTiledRepeatBlend(ProgramIRBuilder* ir, bool rect, ValueID samplerValue,
                                   const Value<Float4>& color, const Value<Float2>& clampedCoord,
                                   const Value<Float2>& repeatCoord, const Value<Float1>& errX,
                                   const Value<Float1>& errY, int repeatX, int repeatY) {
  if (rect) {
    return TiledRepeatBlendRectOp::Emit(ir, Value<Texture2DRect>::Unchecked(ir, samplerValue),
                                        color, clampedCoord, repeatCoord, errX, errY, repeatX,
                                        repeatY);
  }
  return TiledRepeatBlendOp::Emit(ir, Value<Texture2D>::Unchecked(ir, samplerValue), color,
                                  clampedCoord, repeatCoord, errX, errY, repeatX, repeatY);
}

/// The per-axis tiled read state: the text route spells these as call literals, so the IR carries
/// the same numbers.
struct TiledReadModes {
  int axisX = 0;
  int axisY = 0;
  bool clampX = false;
  bool clampY = false;
  bool repeatX = false;
  bool repeatY = false;
  bool borderLinearX = false;
  bool borderLinearY = false;
  bool borderNearestX = false;
  bool borderNearestY = false;
  bool mipmapX = false;
  bool mipmapY = false;
};

/// The IR twin of the tiled read tail: the clamp, the axis map, the tap read and the seam and
/// border passes, with each library helper as one call the printed body links. Returns the read
/// color before the sampler's channel selection.
ValueID EmitTiledReadIR(ProgramIRBuilder* ir, ValueID samplerValue, ValueID texCoord,
                        ValueID subset, ValueID clampRect, ValueID dimensions, ValueID strictSubset,
                        const TiledReadModes& modes, bool rectSampler) {
  // The optional inputs keep their invalid form at this boundary; the typed handles are created
  // only after the fallbacks resolve them.
  const auto zero = Value<Float1>::Unchecked(ir, ir->CreateConstant(0.0f));
  const auto subset4 =
      Value<Float4>::Unchecked(ir, subset == INVALID_VALUE_ID ? zeroColorIR(ir) : subset);
  const auto clamp4 =
      Value<Float4>::Unchecked(ir, clampRect == INVALID_VALUE_ID ? zeroColorIR(ir) : clampRect);
  const auto texCoord2 = Value<Float2>::Unchecked(ir, texCoord);
  const auto dimensions2 =
      dimensions == INVALID_VALUE_ID ? Value<Float2>() : Value<Float2>::Unchecked(ir, dimensions);
  const auto inCoord = dimensions2.id() == INVALID_VALUE_ID ? texCoord2 : texCoord2 / dimensions2;
  const auto axisX = TiledAxisCoordOp::Emit(ir, Scalar(inCoord, "x"), Scalar(subset4, "x"),
                                            Scalar(subset4, "z"), modes.axisX);
  const auto axisY = TiledAxisCoordOp::Emit(ir, Scalar(inCoord, "y"), Scalar(subset4, "y"),
                                            Scalar(subset4, "w"), modes.axisY);
  const auto subsetCoord = Vec2(ir, Scalar(axisX, "x"), Scalar(axisY, "x"));
  auto clamped = Vec2(ir, AxisClamp(ir, Scalar(subsetCoord, "x"), clamp4, "x", "z", modes.clampX),
                      AxisClamp(ir, Scalar(subsetCoord, "y"), clamp4, "y", "w", modes.clampY));
  const auto strict4 = strictSubset == INVALID_VALUE_ID
                           ? Value<Float4>()
                           : Value<Float4>::Unchecked(ir, strictSubset);
  if (strict4.id() != INVALID_VALUE_ID) {
    clamped = ClampSubsetOp::Emit(ir, clamped, strict4);
  }
  const auto scaled = ScaleCoord(clamped, dimensions2);
  auto extraX = Scalar(axisX, "y");
  auto extraY = Scalar(axisY, "y");
  if (modes.mipmapX) {
    extraX = AxisClamp(ir, extraX, clamp4, "x", "z", modes.clampX);
  }
  if (modes.mipmapY) {
    extraY = AxisClamp(ir, extraY, clamp4, "y", "w", modes.clampY);
  }
  const auto weightX = Scalar(axisX, "z");
  const auto weightY = Scalar(axisY, "z");
  const auto clampedX = Scalar(clamped, "x");
  const auto clampedY = Scalar(clamped, "y");
  Value<Float4> color;
  if (modes.mipmapX && modes.mipmapY) {
    const auto tapX = ScaleCoord(Vec2(ir, extraX, clampedY), dimensions2);
    const auto tapY = ScaleCoord(Vec2(ir, clampedX, extraY), dimensions2);
    const auto tapXY = ScaleCoord(Vec2(ir, extraX, extraY), dimensions2);
    color = EmitTiledSample4(ir, rectSampler, samplerValue, scaled, tapX, tapY, tapXY, weightX,
                             weightY);
  } else if (modes.mipmapX) {
    const auto tapX = ScaleCoord(Vec2(ir, extraX, clampedY), dimensions2);
    color = EmitTiledSample2(ir, rectSampler, samplerValue, scaled, tapX, weightX);
  } else if (modes.mipmapY) {
    const auto tapY = ScaleCoord(Vec2(ir, clampedX, extraY), dimensions2);
    color = EmitTiledSample2(ir, rectSampler, samplerValue, scaled, tapY, weightY);
  } else {
    color = EmitTiledSample1(ir, rectSampler, samplerValue, scaled);
  }
  const bool needErrX = modes.repeatX || modes.borderLinearX;
  const bool needErrY = modes.repeatY || modes.borderLinearY;
  const auto errX = needErrX ? Scalar(subsetCoord, "x") - clampedX : zero;
  const auto errY = needErrY ? Scalar(subsetCoord, "y") - clampedY : zero;
  if (modes.repeatX || modes.repeatY) {
    const auto repeatX =
        modes.repeatX ? TiledRepeatCoordOp::Emit(ir, errX, Scalar(clamp4, "x"), Scalar(clamp4, "z"))
                      : zero;
    const auto repeatY =
        modes.repeatY ? TiledRepeatCoordOp::Emit(ir, errY, Scalar(clamp4, "y"), Scalar(clamp4, "w"))
                      : zero;
    const auto repeatCoord = ScaleCoord(Vec2(ir, repeatX, repeatY), dimensions2);
    color = EmitTiledRepeatBlend(ir, rectSampler, samplerValue, color, scaled, repeatCoord, errX,
                                 errY, modes.repeatX ? 1 : 0, modes.repeatY ? 1 : 0);
  }
  if (modes.borderLinearX || modes.borderLinearY) {
    color = TiledBorderLinearOp::Emit(ir, color, errX, errY, modes.borderLinearX ? 1 : 0,
                                      modes.borderLinearY ? 1 : 0);
  }
  if (modes.borderNearestX || modes.borderNearestY) {
    color = TiledBorderNearestOp::Emit(ir, color, inCoord, subset4, modes.borderNearestX ? 1 : 0,
                                       modes.borderNearestY ? 1 : 0);
  }
  return color.id();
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
  const bool borderNearestX = sampling.shaderModeX == ShaderMode::ClampToBorderNearest;
  const bool borderNearestY = sampling.shaderModeY == ShaderMode::ClampToBorderNearest;
  if (repeatX) {
    description->flags |= TiledFlags(TiledReadFlag::RepeatX);
  }
  if (repeatY) {
    description->flags |= TiledFlags(TiledReadFlag::RepeatY);
  }
  if (borderLinearX) {
    description->flags |= TiledFlags(TiledReadFlag::BorderLinearX);
  }
  if (borderLinearY) {
    description->flags |= TiledFlags(TiledReadFlag::BorderLinearY);
  }
  if (borderNearestX) {
    description->flags |= TiledFlags(TiledReadFlag::BorderNearestX);
  }
  if (borderNearestY) {
    description->flags |= TiledFlags(TiledReadFlag::BorderNearestY);
  }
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

void GLSLTiledTextureEffect::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto textureView = getTextureView();
  if (textureView == nullptr) {
    // emit a transparent color as the output color.
    return;
  }
  auto texCoordValue = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  if (args.coordinateOverride != INVALID_VALUE_ID) {
    texCoordValue = args.coordinateOverride;
  }
  Sampling sampling(textureView, samplerState, subset);
  const auto& sampler = (*args.textureSamplers)[0];
  const auto samplerVar = args.programBuilder->samplerVariable(sampler);
  const auto samplerName = samplerVar.name();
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
    const std::string typeSuffix = samplerVar.type() == SLType::Texture2DRectSampler ? "Rect" : "";
    const int modeX = AxisModeOf(sampling.shaderModeX);
    const int modeY = AxisModeOf(sampling.shaderModeY);
    const bool mipmapX = modeX == 2;
    const bool mipmapY = modeY == 2;
    // The linear repeat modes need the seam blend whether or not they also carry a mipmap seam,
    // so this pair is judged on the original mode, not on the coordinate-transform class above.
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

    if (args.samplerValue(sampler) != INVALID_VALUE_ID) {
      auto ir = args.irBuilder;
      TiledReadModes modes = {};
      modes.axisX = modeX;
      modes.axisY = modeY;
      modes.clampX = useClamp[0];
      modes.clampY = useClamp[1];
      modes.repeatX = repeatX;
      modes.repeatY = repeatY;
      modes.borderLinearX = borderLinearX;
      modes.borderLinearY = borderLinearY;
      modes.borderNearestX = borderNearestX;
      modes.borderNearestY = borderNearestY;
      modes.mipmapX = mipmapX;
      modes.mipmapY = mipmapY;
      const auto subsetValue = ids.subset;
      const auto clampValue = ids.clamp;
      const auto dimensionsValue = ids.dimensions;
      auto strictSubset = INVALID_VALUE_ID;
      if (constraint == SrcRectConstraint::Strict) {
        strictSubset = args.inputSubsetValue;
        if (strictSubset != INVALID_VALUE_ID && dimensionsValue != INVALID_VALUE_ID) {
          const auto low = ir->CreateBinary(IRBinaryOp::Div, ir->CreateSwizzle(strictSubset, "xy"),
                                            dimensionsValue);
          const auto high = ir->CreateBinary(IRBinaryOp::Div, ir->CreateSwizzle(strictSubset, "zw"),
                                             dimensionsValue);
          strictSubset = ir->CreateConstruct(SLType::Float4, {low, high});
        }
      }
      const auto coordValue = texCoordValue;
      textureValue =
          EmitTiledReadIR(ir, args.samplerValue(sampler), coordValue, subsetValue, clampValue,
                          dimensionsValue, strictSubset, modes, typeSuffix == "Rect");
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
}  // namespace tgfx
