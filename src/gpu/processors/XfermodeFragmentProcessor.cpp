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

#include "XfermodeFragmentProcessor.h"
#include <algorithm>
#include "GeneratedOps.gen.h"
#include "gpu/UniformData.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/processors/ConstColorProcessor.h"
#include "gpu/processors/TextureEffect.h"

namespace tgfx {

PlacementPtr<FragmentProcessor> XfermodeFragmentProcessor::MakeFromSrcProcessor(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> src, BlendMode mode) {
  return MakeFromTwoProcessors(allocator, std::move(src), nullptr, mode);
}

PlacementPtr<FragmentProcessor> XfermodeFragmentProcessor::MakeFromDstProcessor(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> dst, BlendMode mode) {
  return MakeFromTwoProcessors(allocator, nullptr, std::move(dst), mode);
}

std::string XfermodeFragmentProcessor::name() const {
  switch (child) {
    case Child::TwoChild:
      return "XfermodeFragmentProcessor - two";
    case Child::DstChild:
      return "XfermodeFragmentProcessor - dst";
    case Child::SrcChild:
      return "XfermodeFragmentProcessor - src";
  }
  return "XfermodeFragmentProcessor";
}

XfermodeFragmentProcessor::XfermodeFragmentProcessor(PlacementPtr<FragmentProcessor> src,
                                                     PlacementPtr<FragmentProcessor> dst,
                                                     BlendMode mode)
    : FragmentProcessor(ClassID()), mode(mode) {
  if (src && dst) {
    child = Child::TwoChild;
    registerChildProcessor(std::move(src));
    registerChildProcessor(std::move(dst));
  } else if (src) {
    child = Child::SrcChild;
    registerChildProcessor(std::move(src));
  } else {
    child = Child::DstChild;
    registerChildProcessor(std::move(dst));
  }
}

void XfermodeFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(static_cast<uint32_t>(mode) | (static_cast<uint32_t>(child) << 16));
}

PlacementPtr<FragmentProcessor> XfermodeFragmentProcessor::MakeFromTwoProcessors(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> src,
    PlacementPtr<FragmentProcessor> dst, BlendMode mode) {
  if (src == nullptr && dst == nullptr) {
    return nullptr;
  }
  switch (mode) {
    case BlendMode::Clear:
      return ConstColorProcessor::Make(allocator, PMColor::Transparent(), InputMode::Ignore);
    case BlendMode::Src:
      return src;
    case BlendMode::Dst:
      return dst;
    default:
      return allocator->make<XfermodeFragmentProcessor>(std::move(src), std::move(dst), mode);
  }
}

ValueID InputOrWhite(ProgramIRBuilder* ir, ValueID inputValue) {
  if (inputValue != INVALID_VALUE_ID) {
    return inputValue;
  }
  const auto one = ir->CreateConstant(1.0f);
  return ir->CreateConstruct(SLType::Float4, {one, one, one, one});
};
#define EMIT_XP_CASE(name)                                                                         \
  case BlendMode::name:                                                                            \
    return XpBlend##name##Op::Emit(ir, Value<Float4>::Make(ir, src), Value<Float4>::Make(ir, dst), \
                                   Value<Float4>::Make(ir, dstSrcAlpha),                           \
                                   Value<Float4>::Make(ir, srcDstAlpha))                           \
        .id();
ValueID EmitBlend(ProgramIRBuilder* ir, BlendMode blendMode, ValueID src, ValueID dst) {
  const auto srcAlpha = ir->CreateSwizzle(src, "aaaa");
  const auto dstAlpha = ir->CreateSwizzle(dst, "aaaa");
  const auto dstSrcAlpha = Mul(ir, dst, srcAlpha);
  const auto srcDstAlpha = Mul(ir, src, dstAlpha);
  switch (blendMode) {
    EMIT_XP_CASE(Clear)
    EMIT_XP_CASE(Src)
    EMIT_XP_CASE(Dst)
    EMIT_XP_CASE(SrcOver)
    EMIT_XP_CASE(DstOver)
    EMIT_XP_CASE(SrcIn)
    EMIT_XP_CASE(DstIn)
    EMIT_XP_CASE(SrcOut)
    EMIT_XP_CASE(DstOut)
    EMIT_XP_CASE(SrcATop)
    EMIT_XP_CASE(DstATop)
    EMIT_XP_CASE(Xor)
    EMIT_XP_CASE(PlusLighter)
    EMIT_XP_CASE(Modulate)
    EMIT_XP_CASE(Screen)
    EMIT_XP_CASE(Overlay)
    EMIT_XP_CASE(Darken)
    EMIT_XP_CASE(Lighten)
    EMIT_XP_CASE(ColorDodge)
    EMIT_XP_CASE(ColorBurn)
    EMIT_XP_CASE(HardLight)
    EMIT_XP_CASE(SoftLight)
    EMIT_XP_CASE(Difference)
    EMIT_XP_CASE(Exclusion)
    EMIT_XP_CASE(Multiply)
    EMIT_XP_CASE(Hue)
    EMIT_XP_CASE(Saturation)
    EMIT_XP_CASE(Color)
    EMIT_XP_CASE(Luminosity)
    EMIT_XP_CASE(PlusDarker)
  }
  return INVALID_VALUE_ID;
};
#undef EMIT_XP_CASE

/// The opaque input the children read: vec4(input.rgb, 1.0).
ValueID OpaqueInput(ProgramIRBuilder* ir, ValueID input) {
  const auto rgb = ir->CreateSwizzle(input, "rgb");
  const auto one = ir->CreateConstant(1.0f);
  return ir->CreateConstruct(SLType::Float4, {rgb, one});
}

void XfermodeFragmentProcessor::emitCode(EmitArgs& args) const {
  // The IR route is the only route: the blend mode is a processor key constant, so it is
  // resolved at program build time — the emitted call names the one mode function this draw
  // uses, and the shader carries no runtime mode dispatch at all.
  auto& e = args.emit;
  auto* ir = e.ir;
  const auto input = e.inputOrWhite();
  // The opaque input the children read: vec4(input.rgb, 1.0).
  const auto opaque = OpaqueInput(ir, input.id());
  if (child == XfermodeFragmentProcessor::Child::TwoChild) {
    const auto srcValue = emitChildIR(0, "xfer_src", args, opaque);
    const auto dstValue = emitChildIR(1, "xfer_dst", args, opaque);
    const auto blended = EmitBlend(ir, mode, srcValue, dstValue);
    // The epilogue re-multiplies through the input's alpha (the text tail's tgfxMulAlpha).
    e.out(MulAlphaOp::Emit(ir, Value<Float4>::Make(ir, blended), input));
    return;
  }
  // The single-child form hands the child the opaque input too: the child's own epilogue
  // modulates through that input's alpha.
  const auto childValue = emitChildIR(0, "child", args, opaque);
  // The single-child form blends the child against the input; which side is src depends on the
  // child kind (the text route's argument order).
  const auto src = child == XfermodeFragmentProcessor::Child::DstChild ? input.id() : childValue;
  const auto dst = child == XfermodeFragmentProcessor::Child::DstChild ? childValue : input.id();
  e.out(Value<Float4>::Make(ir, EmitBlend(ir, mode, src, dst)));
}

}  // namespace tgfx
