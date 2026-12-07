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

#pragma once

#include <memory>
#include "XferFacts.h"
#include "gpu/FragmentShaderBuilder.h"
#include "gpu/UniformData.h"
#include "gpu/emit/XferEmit.h"
#include "gpu/emit/ShaderCtx.h"
#include "gpu/ir/ProgramIR.h"
#include "gpu/processors/Processor.h"
#include "gpu/proxies/TextureProxy.h"

namespace tgfx {
class ProgramIRBuilder;

class XferProcessor : public Processor {
 public:
  /// The raw emission facts live in the base struct so the typed view can read them without the
  /// two headers including each other.
  struct EmitArgs : public detail::XferEmitArgs {
    EmitArgs(FragmentShaderBuilder* fragBuilder, ProgramBuilder* programBuilder,
             std::string outputColor, const SamplerHandle dstTextureSamplerHandle,
             ProgramIRBuilder* irBuilder = nullptr, ValueID inputColorValue = INVALID_VALUE_ID,
             ValueID inputCoverageValue = INVALID_VALUE_ID, ValueID outputValue = INVALID_VALUE_ID)
        : fragBuilder(fragBuilder), programBuilder(programBuilder),
          outputColor(std::move(outputColor)), dstTextureSamplerHandle(dstTextureSamplerHandle),
          emit(irBuilder, this) {
      this->irBuilder = irBuilder;
      this->inputColorValue = inputColorValue;
      this->inputCoverageValue = inputCoverageValue;
      this->outputValue = outputValue;
      ctx.ir = irBuilder;
      ctx.programBuilder = programBuilder;
      ctx.rawInput = inputColorValue;
      ctx.rawInputCoverage = inputCoverageValue;
      ctx.rawOutput = outputValue;
    }
    ValueID samplerValue(SamplerHandle handle) const {
      if (samplerValues == nullptr || handle.toIndex() >= samplerValues->size()) {
        return INVALID_VALUE_ID;
      }
      return (*samplerValues)[handle.toIndex()];
    }
    FragmentShaderBuilder* fragBuilder;
    ProgramBuilder* programBuilder;
    const std::string outputColor;
    const SamplerHandle dstTextureSamplerHandle;
    /// The typed view of this emission. It reads the fields above when an accessor is called, so
    /// the sampler table the program builder fills in after construction is seen by it.
    const XferEmit emit;
    /// The one emission surface every processor kind shares. It names the same builder and the same
    /// values as the fields above, so a processor may read through it while the stage-specific
    /// views are retired.
    ShaderCtx ctx = {};
  };

  virtual const TextureView* dstTextureView() const {
    return nullptr;
  }

  virtual void emitCode(const EmitArgs& args) const = 0;

  virtual void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const = 0;

 protected:
  explicit XferProcessor(uint32_t classID) : Processor(classID) {
  }
};
}  // namespace tgfx
