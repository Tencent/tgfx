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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/SLType.h"
#include "gpu/printers/TextDialect.h"

namespace tgfx {

/// The WGSL spelling of one interface type. The interface validation rejects a type no shell can
/// spell, so the fallback is unreachable.
const char* WGSLTypeName(SLType type);

/// The WGSL dialect the body printer and the WebGPU shell share. It sits outside the WebGPU backend
/// directory so a native build (and its tests) spell WGSL bodies with the production dialect instead
/// of a copy that can drift from it.
const TextDialect& WGSLDialect();

}  // namespace tgfx
