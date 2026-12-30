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
#include "gpu/UniformData.h"
#include "gpu/emit/ShaderCtx.h"
#include "gpu/processors/Processor.h"
#include "gpu/proxies/TextureProxy.h"

namespace tgfx {
class ResourceAllocator;

class XferProcessor : public Processor {
 public:
  /**
   * Registers resources used by this processor with the allocator before execution.
   */
  virtual void prepare(ResourceAllocator*) {
  }

  virtual const TextureView* dstTextureView() const {
    return nullptr;
  }

  /// Computes the final color. The builder, the source color and coverage, the destination copy and
  /// the samplers all travel through the context, so an xfer body names no id; the returned value
  /// is what the program stores into its fragment output.
  virtual Value<Float4> emitCode(const ShaderCtx& ctx) const = 0;

  virtual void setData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const = 0;

 protected:
  explicit XferProcessor(uint32_t classID) : Processor(classID) {
  }
};
}  // namespace tgfx
