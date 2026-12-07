/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "ColorSpaceXFormEffect.h"
#include "GeneratedOps.gen.h"
#include "gpu/ColorSpaceXformHelper.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {

namespace {
/// The color the transform reads: the child's output, or the white a top-level emission sees.
ValueID InputColorIR(FragmentProcessor::EmitArgs& args) {
  if (args.inputValue != INVALID_VALUE_ID) {
    return args.inputValue;
  }
  return ConstantVec4(args.irBuilder, 1.0f);
}

}  // namespace

PlacementPtr<FragmentProcessor> ColorSpaceXformEffect::Make(BlockAllocator* allocator,
                                                            ColorSpace* src, AlphaType srcAT,
                                                            ColorSpace* dst, AlphaType dstAT) {
  return Make(allocator, std::make_shared<ColorSpaceXformSteps>(src, srcAT, dst, dstAT));
}

PlacementPtr<FragmentProcessor> ColorSpaceXformEffect::Make(
    BlockAllocator* allocator, std::shared_ptr<ColorSpaceXformSteps> colorXform) {
  return allocator->make<ColorSpaceXformEffect>(std::move(colorXform));
}

void ColorSpaceXformEffect::emitCode(EmitArgs& args) const {
  auto& ctx = args.ctx;
  ColorSpaceXformHelper helper{};
  helper.emitCode(colorSpaceXformSteps.get(), args.irBuilder);
  const bool recordIR = args.outputValue != INVALID_VALUE_ID;
  if (helper.isNoop()) {
    if (recordIR) {
      const auto source = InputColorIR(args);
      if (source != INVALID_VALUE_ID) {
        args.irBuilder->StoreOutput(args.outputValue, source);
      }
    }
    return;
  }
  uint32_t flags = helper.flagsMask();
  int srcTFType = TFTypeToIndex(helper.srcTFType());
  int dstTFType = TFTypeToIndex(helper.dstTFType());
  // A transfer-function family the shared curve does not implement takes the identity arm: its
  // stage leaves the flags, matching the no-op form the inline emission produced for the kind.
  if (srcTFType < 0) {
    flags &= ~2u;
    srcTFType = 0;
  }
  if (dstTFType < 0) {
    flags &= ~8u;
    dstTFType = 0;
  }
  if (!recordIR) {
    return;
  }
  // The IR form of the same call: the disabled stages pass the identity value the text route
  // spells as a literal, and the flags mask keeps the function from reading them.
  const auto color = Value<Float4>::Make(ctx.ir, InputColorIR(args));
  const auto srcTF0 = helper.applySrcTF() ? helper.srcTFUniform0()
                                          : Value<Float4>::Make(ctx.ir, ZeroColorIR(ctx.ir));
  const auto srcTF1 = helper.applySrcTF() ? helper.srcTFUniform1()
                                          : Value<Float4>::Make(ctx.ir, ZeroColorIR(ctx.ir));
  const auto srcOOTF = helper.applySrcOOTF() ? helper.srcOOTFUniform()
                                             : Value<Float4>::Make(ctx.ir, ZeroColorIR(ctx.ir));
  const auto gamutXform = helper.applyGamutXform()
                              ? helper.gamutXformUniform()
                              : Value<Float3x3>::Make(ctx.ir, IdentityMatrixIR(ctx.ir));
  const auto dstOOTF = helper.applyDstOOTF() ? helper.dstOOTFUniform()
                                             : Value<Float4>::Make(ctx.ir, ZeroColorIR(ctx.ir));
  const auto dstTF0 = helper.applyDstTF() ? helper.dstTFUniform0()
                                          : Value<Float4>::Make(ctx.ir, ZeroColorIR(ctx.ir));
  const auto dstTF1 = helper.applyDstTF() ? helper.dstTFUniform1()
                                          : Value<Float4>::Make(ctx.ir, ZeroColorIR(ctx.ir));
  const auto result = ColorSpaceXformOp::Emit(ctx, color, static_cast<int>(flags), srcTF0, srcTF1,
                                              static_cast<int>(srcTFType), srcOOTF, gamutXform,
                                              dstOOTF, dstTF0, dstTF1, static_cast<int>(dstTFType));
  if (!result.valid()) {
    ctx.ir->MarkFailed("the color-space transform could not be recorded");
    return;
  }
  ctx.out(result);
}

void ColorSpaceXformEffect::onSetData(UniformData* /*vertexUniformData*/,
                                      UniformData* fragmentUniformData) const {
  ColorSpaceXformHelper helper{};
  helper.setData(fragmentUniformData, colorSpaceXformSteps.get());
}

ColorSpaceXformEffect::ColorSpaceXformEffect(std::shared_ptr<ColorSpaceXformSteps> colorXform)
    : FragmentProcessor(ClassID()), colorSpaceXformSteps(std::move(colorXform)) {
}

void ColorSpaceXformEffect::onComputeProcessorKey(BytesKey* bytesKey) const {
  uint32_t key = ColorSpaceXformSteps::XFormKey(colorSpaceXformSteps.get());
  bytesKey->write(key);
}

}  // namespace tgfx
