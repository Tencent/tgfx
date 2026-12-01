/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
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

#include "FragmentShaderBuilder.h"
#include "ProgramBuilder.h"
#include "SLType.h"
#include "core/utils/Log.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {
FragmentShaderBuilder::FragmentShaderBuilder(ProgramBuilder* program) : ShaderBuilder(program) {
}

void FragmentShaderBuilder::declareCustomOutputColor() {
  auto typeModifier = ShaderVar::TypeModifier::Out;
  auto shaderCaps = programBuilder->getContext()->shaderCaps();
  // The FramebufferFetch feature bit is set exactly when the IR reads the destination color and
  // the device's GL extension fetches through the output variable, so the inout declaration and
  // the extension the feature carries are emitted for the same programs.
  if ((features & PrivateFeature::FramebufferFetch) &&
      !shaderCaps->frameBufferFetchUsesSubpassInput) {
    typeModifier = ShaderVar::TypeModifier::InOut;
  }

  outputs.emplace_back(CUSTOM_COLOR_OUTPUT_NAME, SLType::Float4, typeModifier);
}

ValueID FragmentShaderBuilder::clampToSubsets(ValueID coordValue, ValueID strictSubset,
                                              ValueID drawSubset) {
  if (strictSubset == INVALID_VALUE_ID && drawSubset == INVALID_VALUE_ID) {
    return coordValue;
  }
  const std::string out = "clampedCoord" + std::to_string(clampedCoordIndex++);
  return recordClampSubsetsIR(coordValue, strictSubset, drawSubset, out);
}

ValueID FragmentShaderBuilder::readTexture(SamplerHandle handle, ValueID coordValue,
                                           ValueID strictSubsetValue, ValueID drawSubsetValue,
                                           bool* recorded, ProgramIRBuilder* irBuilder,
                                           ValueID samplerValue) {
  if (recorded != nullptr) {
    *recorded = false;
  }
  auto sampler = programBuilder->samplerVariable(handle);
  const int swizzleCode = ReadSwizzleCode(programBuilder->samplerSwizzle(handle));
  const std::string temp = "tgfxRead" + std::to_string(tempCallIndex++);
  const bool clampInside =
      strictSubsetValue != INVALID_VALUE_ID || drawSubsetValue != INVALID_VALUE_ID;
  if (irBuilder == nullptr || samplerValue == INVALID_VALUE_ID ||
      coordValue == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  // Only the 2D reader carries the subsets as arguments; the rect and external readers apply them
  // as a coordinate clamp, so the clamped value has to exist in the IR before the sample reads it.
  const bool carriesSubset = sampler.type() == SLType::Texture2DSampler;
  const auto sampleCoord = carriesSubset
                               ? coordValue
                               : clampToSubsets(coordValue, strictSubsetValue, drawSubsetValue);
  const auto value = irBuilder->CreateTextureSample(
      samplerValue, sampleCoord, SLType::Float4, temp, sampler.type(), swizzleCode, clampInside,
      strictSubsetValue, drawSubsetValue);
  if (recorded != nullptr) {
    *recorded = value != INVALID_VALUE_ID;
  }
  return value;
}

void FragmentShaderBuilder::onBeforeChildProcEmitCode(const FragmentProcessor* child) const {
  programBuilder->enterProcessorScope(child);
}

void FragmentShaderBuilder::onAfterChildProcEmitCode() const {
  programBuilder->leaveProcessorScope();
}

ValueID FragmentShaderBuilder::emitPerspTextCoord(const CoordValue& coordVar) {
  if (coordVar.type() == SLType::Float2) {
    return coordVar.value();
  }
  if (coordVar.type() == SLType::Float3) {
    const std::string perspCoordName = "persp_" + coordVar.name();
    // The IR definition of the projection: without it a sampler that consumes this coordinate
    // registers an undefined value (the class of unresolved-name failures).
    const auto sourceValue = coordVar.value();
    if (sourceValue == INVALID_VALUE_ID) {
      return INVALID_VALUE_ID;
    }
    auto& ir = programBuilder->programIRBuilder();
    const auto xy = ir.CreateSwizzle(sourceValue, SLType::Float2, "xy");
    const auto z = ir.CreateSwizzle(sourceValue, SLType::Float, "z");
    const auto projected = ir.CreateBinary(IRBinaryOp::Div, SLType::Float2, xy, z);
    const auto perspValue =
        ir.InternValue(perspCoordName, SLType::Float2, Precision::High, IRValueKind::Local);
    if (perspValue == INVALID_VALUE_ID) {
      return INVALID_VALUE_ID;
    }
    ir.Assign({perspValue, ""}, projected);
    return perspValue;
  }
  DEBUG_ASSERT(false);
  return INVALID_VALUE_ID;
}
}  // namespace tgfx
