///////////////////////////////////////////////////////////////////////////////////////////////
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
///////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstddef>
#include <string>
#include <vector>
#include "gpu/SLType.h"
#include "gpu/ir/ProgramIR.h"

namespace tgfx {

/// The component count the type rules reason about: one to four for a scalar or vector, the
/// element count for a matrix, and zero for the types that never take part in component arithmetic.
size_t TypeWidth(SLType type);

/// The scalar family of the type.
TypeFamily FamilyOf(SLType type);

/// The scalar or vector type of one family at the given width, or Void outside one to four.
SLType VectorTypeOf(TypeFamily family, size_t width);

/// Parses a swizzle spelling such as "xy" or "rgba". Returns false for an unknown letter or a
/// spelling longer than four components instead of truncating it.
bool ParseSwizzleMask(const std::string& spelling, SwizzleMask* mask);

/// Checks one binary operation and writes the type its operands produce.
bool TypeCheckBinary(IRBinaryOp op, SLType left, SLType right, SLType* result, std::string* error);

/// Checks one comparison against its operand types and writes the bool type it produces.
bool TypeCheckCompare(IRCompareOp op, SLType left, SLType right, SLType* result,
                      std::string* error);

/// Checks one boolean connective against its operand types and writes the type it produces.
bool TypeCheckLogical(IRLogicalOp op, const std::vector<SLType>& operands, SLType* result,
                      std::string* error);

/// Checks one derivative against its operand type and writes the type it produces.
bool TypeCheckDerivative(SLType operand, SLType* result, std::string* error);

/// Checks one math operation against its operand types and writes the type it produces.
bool TypeCheckMath(IRMathOp op, const std::vector<SLType>& operands, SLType* result,
                   std::string* error);

/// Checks a component selection against its operand and writes the selected type.
bool TypeCheckSwizzle(SLType source, const SwizzleMask& mask, SLType* result, std::string* error);

/// Checks a constructor: one scalar splats, otherwise the operands must flatten to the target.
bool TypeCheckConstruct(SLType target, const std::vector<SLType>& operands, std::string* error);

/// Checks a numeric conversion: matching widths with one integer side and one float side.
bool TypeCheckConvert(SLType source, SLType target, std::string* error);

/// Checks a texture read and writes its result type.
bool TypeCheckSample(SLType sampler, SLType coordinate, SLType* result, std::string* error);

/// Checks one texture read with an explicit level: a float2 coordinate and a float level.
bool TypeCheckSampleLod(SLType sampler, SLType coordinate, SLType level, SLType* result,
                        std::string* error);

/// Checks one texture read with an explicit gradient: a float2 coordinate and one float2 gradient
/// per axis.
bool TypeCheckSampleGrad(SLType sampler, SLType coordinate, SLType dPdx, SLType dPdy,
                         SLType* result, std::string* error);

/// Checks one texture size query: a sampler and an int level, whose result is an int2.
bool TypeCheckTextureSize(SLType sampler, SLType level, SLType* result, std::string* error);

/// Checks one texel read: an int2 coordinate and an int level.
bool TypeCheckImageFetch(SLType sampler, SLType coordinate, SLType level, SLType* result,
                         std::string* error);

/// Checks a call's argument types against the operator's declared parameters.
bool TypeCheckCall(const OperatorDesc& desc, const std::vector<SLType>& argTypes,
                   std::string* error);

/// Checks that a loop's initial value, bound and step are all int.
bool TypeCheckLoopHeader(SLType init, SLType bound, SLType step, std::string* error);

/// Checks that a branch test compares two values of one numeric type. A matrix is refused: it has
/// no single answer to whether it equals another, and the languages spell its comparison apart.
bool TypeCheckBranchTest(SLType left, SLType right, std::string* error);

/// Checks that a value of srcType can be written into a destination of dstType, narrowed to the
/// component spelling when one is given: the two sides must share a numeric family.
bool TypeCheckAssign(SLType dstType, const SwizzleMask& swizzle, SLType srcType,
                     std::string* error);

}  // namespace tgfx
