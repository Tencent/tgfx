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

#include "gpu/ProgramBuilder.h"
#include "gpu/metal/MSLPrinter.h"

namespace tgfx {

/// The Metal route: the same processor walk as the GLSL route, with the records printed as MSL
/// instead of GLSL. The function section comes from the library bundle's MSL section.
std::shared_ptr<Program> ProgramBuilder::finalizeMetalText() {
  return buildTextProgram(MSLPrinter::Dialect(), MSLPrinter::PrintStage);
}

}  // namespace tgfx
