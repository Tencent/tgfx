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
#include "gpu/ProgramInfo.h"
#include "gpu/ResourceAllocator.h"
#include "gpu/ShaderCaps.h"
#include "gpu/emit/Blend.h"

namespace tgfx {

const TextureView* PorterDuffXferProcessor::dstTextureView() const {
  // The copy task or the render target must already have populated the view. Retrying a
  // failed allocation here would sample a new texture without the destination pixels.
  const auto& proxy = dstTextureInfo.textureProxy;
  return proxy ? proxy->TextureProxy::getTextureView().get() : nullptr;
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
Value<Float4> BlendOutput(const ShaderCtx& ctx, BlendFormula::OutputType type, Value<Float4> src,
                          Value<Float4> cov) {
  switch (type) {
    case BlendFormula::OutputType::None:
      return ctx.zero();
    case BlendFormula::OutputType::Coverage:
      return cov;
    case BlendFormula::OutputType::Modulate:
      return src * cov;
    case BlendFormula::OutputType::SAModulate:
      return src.a() * cov;
    case BlendFormula::OutputType::ISAModulate: {
      const auto inverse = ctx.constant(1.0f) - src.a();
      return inverse * cov;
    }
    case BlendFormula::OutputType::ISCModulate: {
      const auto inverse = ctx.one() - src;
      return inverse * cov;
    }
  }
  return ctx.zero();
}

struct BlendTerms {
  Value<Float4> primary = {};
  Value<Float4> secondary = {};
  Value<Float4> dst = {};
};

// Alpha factors scale all channels by one scalar. Color factors remain component-wise.
Value<Float4> ApplyBlendFactor(const ShaderCtx& ctx, const BlendTerms& terms, Value<Float4> base,
                               BlendFactor factor) {
  switch (factor) {
    case BlendFactor::Zero:
      return ctx.zero();
    case BlendFactor::One:
      return base;
    case BlendFactor::Src:
      return base * terms.primary;
    case BlendFactor::OneMinusSrc: {
      const auto inverse = ctx.one() - terms.primary;
      return base * inverse;
    }
    case BlendFactor::Dst:
      return base * terms.dst;
    case BlendFactor::OneMinusDst: {
      const auto inverse = ctx.one() - terms.dst;
      return base * inverse;
    }
    case BlendFactor::SrcAlpha:
      return base * terms.primary.a();
    case BlendFactor::OneMinusSrcAlpha: {
      const auto inverse = ctx.constant(1.0f) - terms.primary.a();
      return base * inverse;
    }
    case BlendFactor::DstAlpha:
      return base * terms.dst.a();
    case BlendFactor::OneMinusDstAlpha: {
      const auto inverse = ctx.constant(1.0f) - terms.dst.a();
      return base * inverse;
    }
    case BlendFactor::Src1:
      return base * terms.secondary;
    case BlendFactor::OneMinusSrc1: {
      const auto inverse = ctx.one() - terms.secondary;
      return base * inverse;
    }
    case BlendFactor::Src1Alpha:
      return base * terms.secondary.a();
    case BlendFactor::OneMinusSrc1Alpha: {
      const auto inverse = ctx.constant(1.0f) - terms.secondary.a();
      return base * inverse;
    }
  }
  return {};
}

Value<Float4> ApplyBlendOperation(const ShaderCtx& ctx, Value<Float4> srcTerm,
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
      const auto clamped = Max(sum, ctx.zero());
      return Min(clamped, ctx.one());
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

Value<Float4> PorterDuffXferProcessor::emitCode(const ShaderCtx& ctx) const {
  // The IR route carries the whole blend: the named chain values, the coefficient-mode primary
  // output transform, the destination read (a FragCoord-offset sample of the dst copy), the
  // mode's XpBlend operator, and — for the non-coefficient modes — the coverage mix against the
  // destination.
  const auto src = ctx.inputOrWhite();
  const auto cov = ctx.inputCoverage();
  Value<Float4> dst = {};
  if (ctx.hasDestination()) {
    // A zero-coverage fragment must not overwrite earlier draws with the stale destination copy.
    if (!ctx.requiresUniformControlFlow()) {
      ctx.discard(cov);
    }
    const auto upperLeft = ctx.fragmentUniform<Float2>(DST_TEXTURE_UPPER_LEFT);
    const auto coordScale = ctx.fragmentUniform<Float2>(DST_TEXTURE_COORD_SCALE);
    const auto dstCoord = (ctx.fragCoord() - upperLeft) * coordScale;
    dst = ctx.sampleDestination(dstCoord);
    // Keep the implicit derivative read on a uniform path.
    if (ctx.requiresUniformControlFlow()) {
      ctx.discard(cov);
    }
  } else if (!dstTextureInfo.textureProxy && ctx.supportsFramebufferFetch()) {
    dst = ctx.destinationColor();
  } else {
    ctx.fail("missing blend destination");
    return {};
  }
  BlendFormula formula = {};
  if (BlendModeAsCoeff(blendMode, true, &formula)) {
    const auto primary = BlendOutput(ctx, formula.primaryOutputType(), src, cov);
    // The dual-source coefficient modes read a second stage output; the blend formula names its
    // transform with the same output-type set as the primary one.
    const auto secondary = BlendOutput(ctx, formula.secondaryOutputType(), src, cov);
    const BlendTerms terms{primary, secondary, dst};
    const auto srcWithCoeff = ApplyBlendFactor(ctx, terms, primary, formula.srcFactor());
    const auto dstWithCoeff = ApplyBlendFactor(ctx, terms, dst, formula.dstFactor());
    if (!srcWithCoeff.valid() || !dstWithCoeff.valid()) {
      ctx.fail("blend coefficient value");
      return Value<Float4>();
    }
    return ApplyBlendOperation(ctx, srcWithCoeff, dstWithCoeff, formula.operation());
  }
  const auto blended = EmitBlend(ctx, blendMode, src, dst);
  if (!blended.valid()) return {};
  const auto covered = blended * cov;
  const auto oneMinusCoverage = ctx.one() - cov;
  return covered + oneMinusCoverage * dst;
}

void PorterDuffXferProcessor::setData(UniformData* /*vertexUniformData*/,
                                      UniformData* fragmentUniformData) const {
  auto dstTextureView = this->dstTextureView();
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

void PorterDuffXferProcessor::prepare(ResourceAllocator* resources) {
  resources->acquire(dstTextureInfo.textureProxy);
}
}  // namespace tgfx
