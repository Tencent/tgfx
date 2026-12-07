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

#include "PorterDuffXferProcessor.h"
#include <cstdio>
#include <cstdlib>
#include "GeneratedOps.gen.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/ProgramInfo.h"
#include "gpu/ShaderCaps.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/TextureRead.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

const TextureView* PorterDuffXferProcessor::dstTextureView() const {
  auto textureProxy = dstTextureInfo.textureProxy;
  return textureProxy ? textureProxy->getTextureView().get() : nullptr;
}

void PorterDuffXferProcessor::computeProcessorKey(Context*, BytesKey* bytesKey) const {
  bytesKey->write(classID());
  if (auto textureView = dstTextureView()) {
    TextureView::ComputeTextureKey(textureView->getTexture(), bytesKey);
  }
}

namespace {
constexpr char DST_TEXTURE_UPPER_LEFT[] = "DstTextureUpperLeft";
constexpr char DST_TEXTURE_COORD_SCALE[] = "DstTextureCoordScale";
}  // namespace

namespace {

/// One BlendFormula output-type selection expressed as IR. The primary and the secondary output
/// use the same set of transforms, so both switches collapse onto this one function.
Value<Float4> BlendOutput(BlendFormula::OutputType type, Value<Float4> src, Value<Float4> cov,
                          Value<Float4> one, Value<Float4> zero) {
  switch (type) {
    case BlendFormula::OutputType::None:
      return zero;
    case BlendFormula::OutputType::Coverage:
      return cov;
    case BlendFormula::OutputType::Modulate:
      return src * cov;
    case BlendFormula::OutputType::SAModulate:
      return src.aaaa() * cov;
    case BlendFormula::OutputType::ISAModulate: {
      const auto inverse = one - src.aaaa();
      return inverse * cov;
    }
    case BlendFormula::OutputType::ISCModulate: {
      const auto inverse = one - src;
      return inverse * cov;
    }
  }
  return zero;
}

/// The blend formula's shared values: the primary and secondary coefficient sources, the
/// destination, and the 0/1 vec4 constants. The two coefficient helpers below take it by
/// reference instead of capturing five locals each.
struct BlendTerms {
  Value<Float4> primary = {};
  Value<Float4> secondary = {};
  Value<Float4> dst = {};
  Value<Float4> one = {};
  Value<Float4> zero = {};
};

Value<Float4> ApplyBlendFactor(const BlendTerms& terms, Value<Float4> base, BlendFactor factor) {
  switch (factor) {
    case BlendFactor::Zero:
      return terms.zero;
    case BlendFactor::One:
      return base;
    case BlendFactor::Src:
      return base * terms.primary;
    case BlendFactor::OneMinusSrc: {
      const auto inverse = terms.one - terms.primary;
      return base * inverse;
    }
    case BlendFactor::Dst:
      return base * terms.dst;
    case BlendFactor::OneMinusDst: {
      const auto inverse = terms.one - terms.dst;
      return base * inverse;
    }
    case BlendFactor::SrcAlpha:
      return base * terms.primary.aaaa();
    case BlendFactor::OneMinusSrcAlpha: {
      const auto alpha = terms.primary.aaaa();
      const auto inverse = terms.one - alpha;
      return base * inverse;
    }
    case BlendFactor::DstAlpha:
      return base * terms.dst.aaaa();
    case BlendFactor::OneMinusDstAlpha: {
      const auto alpha = terms.dst.aaaa();
      const auto inverse = terms.one - alpha;
      return base * inverse;
    }
    case BlendFactor::Src1:
      return base * terms.secondary;
    case BlendFactor::OneMinusSrc1: {
      const auto inverse = terms.one - terms.secondary;
      return base * inverse;
    }
    case BlendFactor::Src1Alpha:
      return base * terms.secondary.aaaa();
    case BlendFactor::OneMinusSrc1Alpha: {
      const auto alpha = terms.secondary.aaaa();
      const auto inverse = terms.one - alpha;
      return base * inverse;
    }
  }
  return {};
}

Value<Float4> ApplyBlendOperation(const BlendTerms& terms, Value<Float4> srcTerm,
                                  Value<Float4> dstTerm, BlendOperation operation) {
  switch (operation) {
    case BlendOperation::Min:
      return Min(srcTerm, dstTerm);
    case BlendOperation::Max:
      return Max(srcTerm, dstTerm);
    case BlendOperation::Add:
    case BlendOperation::Subtract:
    case BlendOperation::ReverseSubtract: {
      const auto sum = operation == BlendOperation::Add        ? srcTerm + dstTerm
                       : operation == BlendOperation::Subtract ? srcTerm - dstTerm
                                                               : dstTerm - srcTerm;
      // The additive modes clamp to [0, 1].
      const auto clamped = Max(sum, terms.zero);
      return Min(clamped, terms.one);
    }
  }
  return {};
}
}  // namespace

PlacementPtr<PorterDuffXferProcessor> PorterDuffXferProcessor::Make(BlockAllocator* allocator,
                                                                    BlendMode blend,
                                                                    DstTextureInfo dstTextureInfo) {
  return allocator->make<PorterDuffXferProcessor>(blend, std::move(dstTextureInfo));
}

void PorterDuffXferProcessor::emitCode(const EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  // The IR route carries the whole blend: the named chain values, the coefficient-mode primary
  // output transform, the destination read (a FragCoord-offset sample of the dst copy), the
  // mode's XpBlend operator, and — for the non-coefficient modes — the coverage mix against the
  // destination.
  const auto src = Value<Float4>::Make(ir, args.inputColorValue);
  const auto cov = e.inputCoverage();
  // The zero-coverage early-out: the discard tests the coverage chain, never the color chain, so a
  // premultiplied transparent source still blends against the destination.
  e.discard(cov);
  Value<Float4> dst = {};
  if (args.dstTextureSamplerHandle.isValid()) {
    const auto dstSampler = e.samplerValue(args.dstTextureSamplerHandle);
    if (dstSampler == INVALID_VALUE_ID) {
      ir->MarkFailed("the porter-duff dst sampler has no IR value");
      return;
    }
    const auto upperLeft = FragmentUniform<Float2>(ir, DST_TEXTURE_UPPER_LEFT);
    const auto coordScale = FragmentUniform<Float2>(ir, DST_TEXTURE_COORD_SCALE);
    const auto dstCoord = (e.fragCoord() - upperLeft) * coordScale;
    // The read lands in a named local: every blend form reads the destination more than once,
    // and the text route's single _dstColor sample is what the printed body must reproduce.
    const auto swizzled = Value<Float4>::Make(
        ir, ApplyReadSwizzle(ir, ir->CreateTextureSample(dstSampler, dstCoord.id()),
                             args.programBuilder->samplerSwizzle(args.dstTextureSamplerHandle)));
    const Local<Float4> dstRead(ir, "dstRead", swizzled);
    dst = dstRead.value();
  } else if (args.fragBuilder->getProgramInfo()
                 ->getContext()
                 ->shaderCaps()
                 ->frameBufferFetchSupport) {
    dst = e.destinationColor();
  } else {
    dst = e.one();
  }
  // The coefficient modes follow the BlendFormula fields exactly: the primary-output transform,
  // the src/dst coefficient handlers, the blend operation and the clamp — the text route's
  // AppendCoeffBlend spelled out with IR expressions. The separable modes keep the text route's
  // xpBlendColors-missing fallback: the source chain value passes through unchanged (the coverage
  // mix below still applies).
  BlendFormula formula = {};
  Value<Float4> blended = {};
  if (BlendModeAsCoeff(blendMode, true, &formula)) {
    const auto oneVec = Value<Float4>::Make(ir, ConstantVec4(ir, 1.0f));
    const auto zeroVec = e.zero();
    const auto primary = BlendOutput(formula.primaryOutputType(), src, cov, oneVec, zeroVec);
    // The dual-source coefficient modes read a second stage output; the blend formula names its
    // transform with the same output-type set as the primary one.
    const auto secondary = BlendOutput(formula.secondaryOutputType(), src, cov, oneVec, zeroVec);
    const BlendTerms terms{primary, secondary, dst, oneVec, zeroVec};
    const auto srcWithCoeff = ApplyBlendFactor(terms, primary, formula.srcFactor());
    const auto dstWithCoeff = ApplyBlendFactor(terms, dst, formula.dstFactor());
    if (srcWithCoeff.id() == INVALID_VALUE_ID || dstWithCoeff.id() == INVALID_VALUE_ID) {
      args.irBuilder->ReportMissing("blend coefficient value");
      return;
    }
    blended = ApplyBlendOperation(terms, srcWithCoeff, dstWithCoeff, formula.operation());
  } else {
    // The separable modes call their XpBlend operator: the text route's inline generators
    // (Darken's min, HardLight's component branches, ...) now live in fn/xp/xpBlend_*.inc, one
    // function per mode, and the coverage mix below finishes the tail.
    const auto sepSrcAlpha = src.aaaa();
    const auto sepDstAlpha = dst.aaaa();
    const auto sepDstSrcAlpha = dst * sepSrcAlpha;
    const auto sepSrcDstAlpha = src * sepDstAlpha;
#define EMIT_SEP_CASE(name)                                                          \
  case BlendMode::name:                                                              \
    blended = XpBlend##name##Op::Emit(ir, src, dst, sepDstSrcAlpha, sepSrcDstAlpha); \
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
  if (blended.id() == INVALID_VALUE_ID) {
    ir->MarkFailed("the porter-duff blend mode has no XpBlend operator");
    return;
  }
  auto result = blended;
  if (!BlendModeAsCoeff(blendMode, true)) {
    const auto covered = blended * cov;
    const auto white = e.one();
    const auto oneMinusCoverage = white - cov;
    const auto uncovered = oneMinusCoverage * dst;
    result = covered + uncovered;
  }
  e.out(result);
}

void PorterDuffXferProcessor::setData(UniformData* /*vertexUniformData*/,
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
