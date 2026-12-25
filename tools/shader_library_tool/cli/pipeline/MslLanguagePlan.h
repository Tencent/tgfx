/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "cli/pipeline/TextLanguagePlan.h"

namespace tgfx {

/// The MSL plan: translates with SPIRV-Cross, rejects functions that reference the array wrapper,
/// and carries the wrapper as the constant entry the assembling printer pulls for a stage whose
/// uniform block declares an array.
TextLanguagePlan MslLanguagePlan();

}  // namespace tgfx
