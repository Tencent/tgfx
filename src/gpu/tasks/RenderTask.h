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

#include "core/utils/BlockAllocator.h"
#include "tgfx/gpu/CommandEncoder.h"

namespace tgfx {
class ResourceAllocator;

class RenderTask {
 public:
  explicit RenderTask(BlockAllocator* allocator) : allocator(allocator) {
  }

  virtual ~RenderTask() = default;

  /**
   * Registers resources and task outputs with the allocator before execution.
   */
  virtual void prepare(ResourceAllocator* resources) = 0;

  virtual void execute(CommandEncoder* encoder) = 0;

  /**
   * Called after the batch submission completes. Tasks that prepared output resources should only
   * expose them to other objects when the batch was actually submitted.
   */
  virtual void onSubmitted(bool) {
  }

 protected:
  BlockAllocator* allocator = nullptr;
};
}  // namespace tgfx
