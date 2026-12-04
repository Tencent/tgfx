#include <cstdio>
#include <cstdlib>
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

#include "GLSLPorterDuffXferProcessor.h"
#include "GeneratedOperators.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ProgramInfo.h"
#include "gpu/ShaderCaps.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/printers/ExprPrinter.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "gpu/ops/blend/XpBlendOps.h"

namespace tgfx {
namespace {
// The uniform names the IR registers and the uploads write: one spelling per name, so the
// declaration and the upload can never drift apart.
constexpr char DST_TEXTURE_UPPER_LEFT[] = "DstTextureUpperLeft";
constexpr char DST_TEXTURE_COORD_SCALE[] = "DstTextureCoordScale";
}  // namespace

namespace {

/// One BlendFormula output-type selection expressed as IR. The primary and the secondary output
/// use the same set of transforms, so both switches collapse onto this one function.
ValueID BlendOutputIR(ProgramIRBuilder* ir, BlendFormula::OutputType type, ValueID srcValue,
                      ValueID covValue, ValueID oneVec, ValueID zeroVec) {
  switch (type) {
    case BlendFormula::OutputType::None:
      return zeroVec;
    case BlendFormula::OutputType::Coverage:
      return covValue;
    case BlendFormula::OutputType::Modulate:
      return Mul(ir, srcValue, covValue);
    case BlendFormula::OutputType::SAModulate:
      return Mul(ir, ir->CreateSwizzle(srcValue, "aaaa"), covValue);
    case BlendFormula::OutputType::ISAModulate:
      return Mul(ir, ir->CreateBinary(IRBinaryOp::Sub, oneVec, ir->CreateSwizzle(srcValue, "aaaa")),
                 covValue);
    case BlendFormula::OutputType::ISCModulate:
      return Mul(ir, ir->CreateBinary(IRBinaryOp::Sub, oneVec, srcValue), covValue);
  }
  return zeroVec;
}

/// The blend formula's shared values: the primary and secondary coefficient sources, the
/// destination, and the 0/1 vec4 constants. The two coefficient helpers below take it by
/// reference instead of capturing five locals each.
struct BlendTerms {
  ValueID primary = INVALID_VALUE_ID;
  ValueID secondary = INVALID_VALUE_ID;
  ValueID dst = INVALID_VALUE_ID;
  ValueID one = INVALID_VALUE_ID;
  ValueID zero = INVALID_VALUE_ID;
};

ValueID ApplyBlendFactor(ProgramIRBuilder* ir, const BlendTerms& terms, ValueID base,
                         BlendFactor factor) {
  switch (factor) {
    case BlendFactor::Zero:
      return terms.zero;
    case BlendFactor::One:
      return base;
    case BlendFactor::Src:
      return Mul(ir, base, terms.primary);
    case BlendFactor::OneMinusSrc:
      return Mul(ir, base, ir->CreateBinary(IRBinaryOp::Sub, terms.one, terms.primary));
    case BlendFactor::Dst:
      return Mul(ir, base, terms.dst);
    case BlendFactor::OneMinusDst:
      return Mul(ir, base, ir->CreateBinary(IRBinaryOp::Sub, terms.one, terms.dst));
    case BlendFactor::SrcAlpha:
      return Mul(ir, base, ir->CreateSwizzle(terms.primary, "aaaa"));
    case BlendFactor::OneMinusSrcAlpha:
      return ir->CreateBinary(
          IRBinaryOp::Mul, base,
          ir->CreateBinary(IRBinaryOp::Sub, terms.one, ir->CreateSwizzle(terms.primary, "aaaa")));
    case BlendFactor::DstAlpha:
      return Mul(ir, base, ir->CreateSwizzle(terms.dst, "aaaa"));
    case BlendFactor::OneMinusDstAlpha:
      return ir->CreateBinary(
          IRBinaryOp::Mul, base,
          ir->CreateBinary(IRBinaryOp::Sub, terms.one, ir->CreateSwizzle(terms.dst, "aaaa")));
    case BlendFactor::Src1:
      return Mul(ir, base, terms.secondary);
    case BlendFactor::OneMinusSrc1:
      return Mul(ir, base, ir->CreateBinary(IRBinaryOp::Sub, terms.one, terms.secondary));
    case BlendFactor::Src1Alpha:
      return Mul(ir, base, ir->CreateSwizzle(terms.secondary, "aaaa"));
    case BlendFactor::OneMinusSrc1Alpha:
      return ir->CreateBinary(
          IRBinaryOp::Mul, base,
          ir->CreateBinary(IRBinaryOp::Sub, terms.one, ir->CreateSwizzle(terms.secondary, "aaaa")));
  }
  return INVALID_VALUE_ID;
}
ValueID ApplyBlendOperation(ProgramIRBuilder* ir, const BlendTerms& terms, ValueID srcTerm,
                            ValueID dstTerm, BlendOperation operation) {
  switch (operation) {
    case BlendOperation::Min:
      return ir->CreateBinary(IRBinaryOp::Min, srcTerm, dstTerm);
    case BlendOperation::Max:
      return ir->CreateBinary(IRBinaryOp::Max, srcTerm, dstTerm);
    case BlendOperation::Add:
    case BlendOperation::Subtract:
    case BlendOperation::ReverseSubtract: {
      const auto sum = operation == BlendOperation::Add ? Add(ir, srcTerm, dstTerm)
                       : operation == BlendOperation::Subtract
                           ? ir->CreateBinary(IRBinaryOp::Sub, srcTerm, dstTerm)
                           : ir->CreateBinary(IRBinaryOp::Sub, dstTerm, srcTerm);
      return ir->CreateBinary(IRBinaryOp::Min, ir->CreateBinary(IRBinaryOp::Max, sum, terms.zero),
                              terms.one);
    }
  }
  return INVALID_VALUE_ID;
}
}  // namespace

PlacementPtr<PorterDuffXferProcessor> PorterDuffXferProcessor::Make(BlockAllocator* allocator,
                                                                    BlendMode blend,
                                                                    DstTextureInfo dstTextureInfo) {
  return allocator->make<GLSLPorterDuffXferProcessor>(blend, std::move(dstTextureInfo));
}

GLSLPorterDuffXferProcessor::GLSLPorterDuffXferProcessor(BlendMode blend,
                                                         DstTextureInfo dstTextureInfo)
    : PorterDuffXferProcessor(blend, std::move(dstTextureInfo)) {
}

void GLSLPorterDuffXferProcessor::emitCode(const EmitArgs& args) const {
  auto programBuilder = args.programBuilder;
  if (args.inputColorValue != INVALID_VALUE_ID && args.inputCoverageValue != INVALID_VALUE_ID &&
      args.outputValue != INVALID_VALUE_ID) {
    auto ir = args.irBuilder;
    // The IR route carries the whole blend: the named chain values, the coefficient-mode primary
    // output transform, the destination read (a FragCoord-offset sample of the dst copy), the
    // mode's XpBlend operator, and — for the non-coefficient modes — the coverage mix against the
    // destination. The text tail below stays for the dual-source coefficient modes.
    // The chain values arrive as ids; the guard above already rejected the invalid ones.
    const auto srcValue = args.inputColorValue;
    const auto covValue = args.inputCoverageValue;
    // The text route's zero-coverage early-out: the discard tests the coverage chain, never the
    // color chain, so a premultiplied transparent source still blends against the destination.
    ir->CreateDiscard(covValue);
    ValueID dstValue = INVALID_VALUE_ID;
    if (args.dstTextureSamplerHandle.isValid()) {
      const auto dstSampler = args.samplerValue(args.dstTextureSamplerHandle);
      const auto swizzleCode = ShaderBuilder::ReadSwizzleCode(
          programBuilder->samplerSwizzle(args.dstTextureSamplerHandle));
      if (dstSampler == INVALID_VALUE_ID || swizzleCode < 0) {
        ir->MarkFailed("the porter-duff dst sampler has no IR value");
        return;
      }
      const auto upperLeft = FragmentUniform<Float2>(ir, DST_TEXTURE_UPPER_LEFT);
      const auto coordScale = FragmentUniform<Float2>(ir, DST_TEXTURE_COORD_SCALE);
      const auto dstCoord = (FragCoord2D(ir) - upperLeft) * coordScale;
      // The read lands in a named local: every blend form reads the destination more than once,
      // and the text route's single _dstColor sample is what the printed body must reproduce.
      const auto dstRead = Local<Float4>(
          ir, "dstRead",
          Value<Float4>::Make(ir,
                              ir->CreateTextureSample(dstSampler, dstCoord.id(), {}, swizzleCode)));
      dstValue = dstRead.value().id();
    } else if (args.fragBuilder->getProgramInfo()
                   ->getContext()
                   ->shaderCaps()
                   ->frameBufferFetchSupport) {
      dstValue = ir->CreateValue(SLType::Float4, Precision::High, IRValueKind::Local,
                                 CUSTOM_COLOR_OUTPUT_NAME);
      ir->MarkStageRole(dstValue, IRStageRole::DestinationColor);
    } else {
      const auto one = ir->CreateConstant(1.0f);
      dstValue = ir->CreateConstruct(SLType::Float4, {one, one, one, one});
    }
    // The coefficient modes follow the BlendFormula fields exactly: the primary-output
    // transform, the src/dst coefficient handlers, the blend operation and the clamp — the text
    // route's AppendCoeffBlend spelled out with IR expressions. The separable modes keep the text
    // route's xpBlendColors-missing fallback: the source chain value passes through unchanged
    // (the coverage mix below still applies).
    BlendFormula formula = {};
    ValueID blended = INVALID_VALUE_ID;
    if (BlendModeAsCoeff(blendMode, true, &formula)) {
      const auto one = ir->CreateConstant(1.0f);
      const auto oneVec = ir->CreateConstruct(SLType::Float4, {one, one, one, one});
      const auto zeroVec = ConstantVec4(ir, 0.0f);
      const auto primary =
          BlendOutputIR(ir, formula.primaryOutputType(), srcValue, covValue, oneVec, zeroVec);
      // The dual-source coefficient modes read a second stage output; the blend formula names its
      // transform with the same output-type set as the primary one.
      const auto secondary =
          BlendOutputIR(ir, formula.secondaryOutputType(), srcValue, covValue, oneVec, zeroVec);
      const BlendTerms terms{primary, secondary, dstValue, oneVec, zeroVec};
      const auto srcWithCoeff = ApplyBlendFactor(ir, terms, primary, formula.srcFactor());
      const auto dstWithCoeff = ApplyBlendFactor(ir, terms, dstValue, formula.dstFactor());
      if (srcWithCoeff == INVALID_VALUE_ID || dstWithCoeff == INVALID_VALUE_ID) {
        args.irBuilder->ReportMissing("blend coefficient value");
        return;
      }
      blended = ApplyBlendOperation(ir, terms, srcWithCoeff, dstWithCoeff, formula.operation());
    } else {
      // The separable modes call their XpBlend operator: the text route's inline generators
      // (Darken's min, HardLight's component branches, ...) now live in fn/xp/xpBlend_*.inc, one
      // function per mode, and the coverage mix below finishes the tail.
      const auto sepSrcAlpha = ir->CreateSwizzle(srcValue, "aaaa");
      const auto sepDstAlpha = ir->CreateSwizzle(dstValue, "aaaa");
      const auto sepDstSrcAlpha = Mul(ir, dstValue, sepSrcAlpha);
      const auto sepSrcDstAlpha = Mul(ir, srcValue, sepDstAlpha);
#define EMIT_SEP_CASE(name)                                                    \
  case BlendMode::name:                                                        \
    blended = XpBlend##name##Op::Emit(ir, Value<Float4>::Make(ir, srcValue),   \
                                      Value<Float4>::Make(ir, dstValue),       \
                                      Value<Float4>::Make(ir, sepDstSrcAlpha), \
                                      Value<Float4>::Make(ir, sepSrcDstAlpha)) \
                  .id();                                                       \
    break;
      switch (blendMode) {
        EMIT_SEP_CASE(Overlay)
        EMIT_SEP_CASE(Darken)
        EMIT_SEP_CASE(Lighten)
        EMIT_SEP_CASE(ColorDodge)
        EMIT_SEP_CASE(ColorBurn)
        EMIT_SEP_CASE(HardLight)
        EMIT_SEP_CASE(SoftLight)
        EMIT_SEP_CASE(Difference)
        EMIT_SEP_CASE(Exclusion)
        EMIT_SEP_CASE(Multiply)
        EMIT_SEP_CASE(Hue)
        EMIT_SEP_CASE(Saturation)
        EMIT_SEP_CASE(Color)
        EMIT_SEP_CASE(Luminosity)
        EMIT_SEP_CASE(PlusDarker)
        default:
          break;
      }
#undef EMIT_SEP_CASE
    }
    if (blended == INVALID_VALUE_ID) {
      ir->MarkFailed("the porter-duff blend mode has no XpBlend operator");
      return;
    }
    ValueID result = blended;
    if (!BlendModeAsCoeff(blendMode, true)) {
      const auto covered = Mul(ir, blended, args.inputCoverageValue);
      const auto white = ConstantVec4(ir, 1.0f);
      const auto oneMinusCoverage =
          ir->CreateBinary(IRBinaryOp::Sub, white, args.inputCoverageValue);
      const auto uncovered = Mul(ir, oneMinusCoverage, dstValue);
      result = Add(ir, covered, uncovered);
    }
    ir->StoreOutput(args.outputValue, result);
    return;
  }
}

void GLSLPorterDuffXferProcessor::setData(UniformData* /*vertexUniformData*/,
                                          UniformData* fragmentUniformData) const {
  if (dstTextureInfo.textureProxy == nullptr) {
    return;
  }
  auto dstTextureView = dstTextureInfo.textureProxy->getTextureView();
  if (dstTextureView == nullptr) {
    return;
  }
  fragmentUniformData->setData(
      DST_TEXTURE_UPPER_LEFT,
      std::array<float, 2>{dstTextureInfo.offset.x, dstTextureInfo.offset.y});
  int width;
  int height;
  if (dstTextureView->getTexture()->type() == TextureType::Rectangle) {
    width = 1;
    height = 1;
  } else {
    width = dstTextureView->width();
    height = dstTextureView->height();
  }
  fragmentUniformData->setData(
      DST_TEXTURE_COORD_SCALE,
      std::array<float, 2>{1.f / static_cast<float>(width), 1.f / static_cast<float>(height)});
}
}  // namespace tgfx
