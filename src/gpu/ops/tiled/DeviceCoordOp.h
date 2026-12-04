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

#include "gpu/emit/OpValue.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// The C++ declaration of the device-space coordinate map
/// (src/gpu/shaders/glsl/fn/source/tgfx_device_coord.inc).
struct DeviceCoordOp {
#define TGFX_DEVICECOORD_INPUTS(X) \
  X(Float3x3, matrix)              \
  X(Float2, fragCoord)

  TGFX_OP_DEFINE(TGFX_DEVICECOORD_INPUTS, Float2, DeviceCoord, "tgfxDeviceCoord",
                 "fn/source/tgfx_device_coord.inc")
};
#undef TGFX_DEVICECOORD_INPUTS

}  // namespace tgfx
