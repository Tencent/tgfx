/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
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

#pragma once

#include <string>
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/// Checks the facts the builder cannot decide on its own: what no printer can spell, what two
/// backends lay out differently, and whether the fragment stage ever writes its color output.
/// Everything the builder's own cursors assign is guaranteed at construction and needs no second
/// opinion. Backend-specific binding and capability checks belong to the backend compiler after
/// this pass.
bool ValidateProgramIR(const ProgramIR& program, std::string* error);

}  // namespace tgfx
