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
#include "gpu/hlsl/HLSLPrinter.h"

// <windows.h> (pulled in by the D3D12 headers this backend compiles against) defines `interface`
// as a macro expanding to `struct`, while InterfaceIR's member carries that name.
#ifdef interface
#undef interface
#endif

namespace tgfx {

/// The Direct3D 12 route: the same processor walk as the other text routes, with the bodies
/// printed as HLSL and wrapped in the HLSL shells the D3DCompile step expects.
std::shared_ptr<Program> ProgramBuilder::finalizeHLSLText() {
  return buildTextProgram(HLSLPrinter::Dialect(), HLSLPrinter::PrintStage);
}

}  // namespace tgfx
