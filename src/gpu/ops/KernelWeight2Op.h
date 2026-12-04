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
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/emit/OpValue.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// The C++ declaration of the two-slot kernel weight read
/// (src/gpu/shaders/glsl/fn/source/tgfx_kernel_weight_2.inc):
///   float tgtxKernelWeight2(kernelSlot0, kernelSlot1, offset)
/// Consumed by the 2D blur's runtime loop.
struct KernelWeight2Op {
#define TGFX_KERNELWEIGHT2_INPUTS(X) \
  X(Float4, kernelSlot0)             \
  X(Float4, kernelSlot1)             \
  X(Float1, offset)

  TGFX_OP_DEFINE(TGFX_KERNELWEIGHT2_INPUTS, Float1, KernelWeight2, "tgtxKernelWeight2",
                 "fn/source/tgfx_kernel_weight_2.inc")
};
#undef TGFX_KERNELWEIGHT2_INPUTS

}  // namespace tgfx
