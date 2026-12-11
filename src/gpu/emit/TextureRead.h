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
//  license is distributed on an "as is" basis, without warranties of any kind, either express
//  or implied. see the license for the specific language governing permissions and limitations
//  under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <string>
#include "gpu/Swizzle.h"
#include "gpu/ir/CoordValue.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

/// The perspective divide of a projective texture coordinate, recorded in the IR. A Float2
/// coordinate needs no division and is returned unchanged.
inline ValueID EmitPerspCoordIR(ProgramIRBuilder* ir, const CoordValue& coordVar) {
  if (coordVar.type() == SLType::Float2) {
    return coordVar.value();
  }
  if (ir == nullptr) {
    return INVALID_VALUE_ID;
  }
  if (coordVar.type() != SLType::Float3) {
    // Release has no assert, so the builder records the reason the way every other missing input
    // does; the first failure wins, which keeps the root cause in the report.
    DEBUG_ASSERT(false);
    ir->ReportMissing("a transformed coordinate of a type neither float2 nor float3");
    return INVALID_VALUE_ID;
  }
  const auto sourceValue = coordVar.value();
  if (sourceValue == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  const auto xy = ir->CreateSwizzle(sourceValue, "xy");
  const auto z = ir->CreateSwizzle(sourceValue, "z");
  const auto projected = ir->CreateBinary(IRBinaryOp::Div, xy, z);
  // The IR definition of the projection: without it a sampler that consumes this coordinate
  // registers an undefined value (the class of unresolved-name failures).
  const auto perspValue = ir->InternValue("persp_" + coordVar.name(), SLType::Float2,
                                          Precision::High, IRValueKind::Local);
  if (perspValue == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  ir->Assign({perspValue}, projected);
  return perspValue;
}

/// The subset clamps that precede a texture read: the strict-constraint clamp when strictSubset is
/// present, then the draw-level subset clamp when drawSubset is present. Returns the clamped
/// coordinate value (the input value when no clamp applies).
inline ValueID ClampToSubsetsIR(ProgramIRBuilder* ir, ValueID coordValue, ValueID strictSubset,
                                ValueID drawSubset) {
  if (strictSubset == INVALID_VALUE_ID && drawSubset == INVALID_VALUE_ID) {
    return coordValue;
  }
  if (ir == nullptr || coordValue == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  const std::string out = "clampedCoord" + std::to_string(ir->NextCoordIndex());
  const auto outValue = ir->InternValue(out, SLType::Float2, Precision::High, IRValueKind::Local);
  if (outValue == INVALID_VALUE_ID) {
    return INVALID_VALUE_ID;
  }
  ValueID current = coordValue;
  if (strictSubset != INVALID_VALUE_ID) {
    current = ir->CreateCall(OperatorID::ClampSubset, {current, strictSubset}, out);
  }
  if (drawSubset != INVALID_VALUE_ID) {
    current = ir->CreateCall(OperatorID::ClampSubset, {current, drawSubset}, out);
  }
  ir->Assign({outValue}, current);
  return outValue;
}

}  // namespace tgfx
