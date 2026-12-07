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

#include "gpu/processors/LumaFragmentProcessor.h"
#include "GeneratedOps.gen.h"
#include "core/utils/ColorSpaceHelper.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/UniformStruct.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float1, kr), (Float1, kg), (Float1, kb))

}  // namespace

LumaFragmentProcessor::LumaFragmentProcessor(std::shared_ptr<ColorSpace> colorSpace)
    : FragmentProcessor(ClassID()), _colorSpace(std::move(colorSpace)) {
  ColorMatrix33 tempColorMatrix{};
  if (_colorSpace) {
    _colorSpace->toXYZD50(&tempColorMatrix);
  }
  _lumaFactor = AcquireLumaFactorFromColorSpace(tempColorMatrix);
}

LumaFragmentProcessor::LumaFragmentProcessor(float kr, float kg, float kb)
    : FragmentProcessor(ClassID()), _lumaFactor({kr, kg, kb}) {
}

LumaFragmentProcessor::LumaFactor LumaFragmentProcessor::AcquireLumaFactorFromColorSpace(
    const ColorMatrix33& matrix) {
  ColorMatrix33 tempColorMatrix{};

  NamedPrimaries::Rec601.toXYZD50(&tempColorMatrix);
  if (NearlyEqual(matrix, tempColorMatrix)) {
    return {0.299f, 0.587f, 0.114f};
  }

  NamedPrimaries::Rec2020.toXYZD50(&tempColorMatrix);
  if (NearlyEqual(matrix, tempColorMatrix)) {
    return {0.2627f, 0.678f, 0.0593f};
  }

  if (NearlyEqual(matrix, NamedGamut::AdobeRGB)) {
    return {0.2973f, 0.6274f, 0.0753f};
  }
  return LumaFactor{};
}

PlacementPtr<FragmentProcessor> LumaFragmentProcessor::Make(
    BlockAllocator* allocator, std::shared_ptr<ColorSpace> colorSpace) {
  return allocator->make<LumaFragmentProcessor>(std::move(colorSpace));
}

void LumaFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto p = FParameters::declare(e.ir);
  e.out(LumaOp::Emit(e.ir, e.input(), p.kr, p.kg, p.kb));
}

void LumaFragmentProcessor::onSetData(UniformData* /*vertexUniformData*/,
                                      UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.kr = _lumaFactor.kr;
  p.kg = _lumaFactor.kg;
  p.kb = _lumaFactor.kb;
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
