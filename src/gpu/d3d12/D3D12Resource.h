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

#include "core/utils/ReturnQueue.h"

namespace tgfx {

class D3D12GPU;

/**
 * Base class for D3D12 GPU resources. The GPU calls onRelease() on unreferenced resources while
 * the context is active. During or after shutdown, their destructors must release all owned
 * resources without accessing the GPU or changing the state of any other resource.
 */
class D3D12Resource : public ReturnNode {
 protected:
  /**
   * Frees the underlying D3D12 resources and performs any cleanup that requires a live GPU.
   */
  virtual void onRelease(D3D12GPU* gpu) = 0;

 private:
  friend class D3D12GPU;
};

}  // namespace tgfx
