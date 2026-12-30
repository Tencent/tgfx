/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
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

#include <unordered_map>
#include <vector>
#include "gpu/SamplerHandle.h"
#include "gpu/Swizzle.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {
class Processor;

struct ShaderEmitCaps {
  bool framebufferFetch = false;
  bool requiresUniformControlFlow = false;
  Swizzle destinationReadSwizzle = Swizzle::RGBA();
};

/// Slots follow the draw's binding order. Processor ranges store indices so growing the
/// slot vector never invalidates an earlier processor's handles.
class ShaderResources {
 public:
  ShaderEmitCaps caps = {};

  SamplerHandle addSampler(ProgramIRBuilder& ir, SamplerIR sampler, Swizzle swizzle) {
    const auto index = slots.size();
    const auto value = ir.AddSampler(std::move(sampler));
    if (value == INVALID_VALUE_ID) {
      return {};
    }
    if (ir.Interface().samplers.size() != index + 1) {
      ir.MarkFailed("each texture binding must declare a distinct sampler");
      return {};
    }
    slots.push_back({value, swizzle});
    return SamplerHandle(index);
  }

  size_t samplerCount() const {
    return slots.size();
  }

  void registerProcessor(const Processor* processor, size_t begin, uint32_t owner) {
    processors[processor] = {begin, slots.size() - begin, owner};
  }

  uint32_t processorOwner(const Processor* processor) const {
    const auto iter = processors.find(processor);
    return iter == processors.end() ? NO_UNIFORM_OWNER : iter->second.owner;
  }

  SamplerHandle samplerAt(const Processor* processor, size_t index) const {
    const auto iter = processors.find(processor);
    if (iter == processors.end() || index >= iter->second.count) {
      return {};
    }
    return SamplerHandle(iter->second.begin + index);
  }

  ValueID samplerValue(SamplerHandle handle) const {
    return handle.toIndex() < slots.size() ? slots[handle.toIndex()].value : INVALID_VALUE_ID;
  }

  Swizzle samplerSwizzle(SamplerHandle handle) const {
    return handle.toIndex() < slots.size() ? slots[handle.toIndex()].swizzle : Swizzle::RGBA();
  }

 private:
  struct SamplerSlot {
    ValueID value;
    Swizzle swizzle;
  };
  struct ProcessorResources {
    size_t begin;
    size_t count;
    uint32_t owner;
  };
  std::vector<SamplerSlot> slots = {};
  std::unordered_map<const Processor*, ProcessorResources> processors = {};
};
}  // namespace tgfx
