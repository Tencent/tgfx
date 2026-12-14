///////////////////////////////////////////////////////////////////////////////////////////////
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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/ir/ProgramIRValidation.h"
#include <set>
#include <string>
#include "gpu/SLType.h"
#include "gpu/ir/IRTypeRules.h"

namespace tgfx {
namespace {

/// The interface facts the builder cannot decide, because they are knowledge about the backends
/// rather than about the program: what no printer can spell, and what two backends lay out
/// differently. Everything the builder itself guarantees — locations, bindings, block sizes and
/// member offsets — is assigned by its own cursors and needs no second opinion here.
/// Whether a stage shell can spell the type. The four shell spelling tables cover the whole SLType
/// set except Void, so a declaration that carries Void is exactly the one a shell would previously
/// have replaced with a vec4 fallback.
bool IsShellSpellable(SLType type) {
  return type != SLType::Void;
}

bool IsMatrixType(SLType type) {
  return type == SLType::Float2x2 || type == SLType::Float3x3 || type == SLType::Float4x4;
}

bool IsIntegerType(SLType type) {
  return type == SLType::Int || type == SLType::Int2 || type == SLType::Int3 ||
         type == SLType::Int4;
}

// The common IR is accepted by every backend only for the types they all lower. Half values and
// integer vectors have text spellings, but the SPIR-V route has no type for them, so a program
// carrying one would build on OpenGL and fail on Vulkan.
bool IsPortableValueType(SLType type) {
  switch (type) {
    case SLType::Half:
    case SLType::Half2:
    case SLType::Half3:
    case SLType::Half4:
    case SLType::Int2:
    case SLType::Int3:
    case SLType::Int4:
      return false;
    default:
      return true;
  }
}

bool ValidateInterface(const InterfaceIR& interface, std::string* error) {
  // Every declaration the shells print must carry a type they can spell. A shell used to fall back
  // to a vec4 when a spelling was missing, which produced a shader compiled against a type the
  // upload never wrote; rejecting the declaration here names it instead of hiding it.
  for (const auto& attribute : interface.attributes) {
    if (!IsShellSpellable(attribute.type)) {
      *error = "attribute '" + attribute.name + "' has no type a stage shell can spell";
      return false;
    }
    if (IsMatrixType(attribute.type)) {
      *error = "attribute '" + attribute.name + "' cannot carry a matrix";
      return false;
    }
  }
  for (const auto& varying : interface.varyings) {
    if (!IsShellSpellable(varying.type)) {
      *error = "varying '" + varying.name + "' has no type a stage shell can spell";
      return false;
    }
    if (IsMatrixType(varying.type)) {
      *error = "varying '" + varying.name + "' cannot carry a matrix";
      return false;
    }
    if (IsIntegerType(varying.type) && !varying.flat) {
      *error = "varying '" + varying.name + "' carries an integer and must be flat";
      return false;
    }
  }
  for (const auto& sampler : interface.samplers) {
    if (!IsShellSpellable(sampler.type)) {
      *error = "sampler '" + sampler.name + "' has no type a stage shell can spell";
      return false;
    }
  }
  // Half-typed attributes are rejected here instead of at print time: no printer can spell a
  // half vertex attribute, and a silent drop would lose the draw without a trace.
  for (const auto& attribute : interface.attributes) {
    if (attribute.type == SLType::Half || attribute.type == SLType::Half2 ||
        attribute.type == SLType::Half3 || attribute.type == SLType::Half4) {
      *error = "attribute '" + attribute.name + "' uses a Half type the printers cannot spell";
      return false;
    }
  }
  for (const auto& uniform : interface.uniforms) {
    if (!IsShellSpellable(uniform.type)) {
      *error = "uniform '" + uniform.name + "' has no type a stage shell can spell";
      return false;
    }
    if (uniform.type == SLType::Float2x2) {
      // CPU std140 gives every mat2 column a 16-byte stride (32 bytes total), while MSL and WGSL
      // use the native 8-byte column stride (16 bytes total), so the second column and every
      // member after it read from different offsets.
      *error = "uniform '" + uniform.name +
               "' is a mat2 whose std140 layout differs from Metal and WebGPU";
      return false;
    }
    if (uniform.type == SLType::Float3 || uniform.type == SLType::Int3) {
      // std140 packs the next member right behind a vec3, at +12; MSL and WGSL give float3 an
      // alignment of 16 and start the member at +16, so the CPU upload would land four bytes
      // early on Metal and WebGPU. HLSL can pin the offset; these two languages cannot.
      for (const auto& next : interface.uniforms) {
        if (next.stage == uniform.stage && next.offset == uniform.offset + 12) {
          *error = "uniform '" + uniform.name +
                   "' is a vec3 with its next member packed at +12, which Metal and WebGPU place "
                   "at +16";
          return false;
        }
      }
    }
    if (uniform.count < 2) {
      continue;
    }
    // MSL and WGSL stride an array element by its natural size, which equals the std140 stride
    // only for the types below: a float2 array (std140 stride 16, native 8) would silently read
    // the wrong elements on Metal and WebGPU.
    bool portable = false;
    switch (uniform.type) {
      case SLType::Float3:
      case SLType::Int3:
      case SLType::Float4:
      case SLType::Int4:
      case SLType::Float3x3:
      case SLType::Float4x4:
        portable = true;
        break;
      default:
        break;
    }
    if (!portable) {
      *error = "uniform array '" + uniform.name +
               "' uses an element type whose stride differs on Metal and WebGPU";
      return false;
    }
  }
  return true;
}

bool ValidateValueTypes(const ProgramIR& program, std::string* error) {
  for (const auto& value : program.values) {
    if (IsPortableValueType(value.type)) {
      continue;
    }
    *error = "value '" + (value.debugName.empty() ? std::to_string(value.id) : value.debugName) +
             "' uses " + SLTypeName(value.type) + ", which the backends do not all lower";
    return false;
  }
  return true;
}

/// Every store carries the shape its emitters lower: a component selection must fit the destination
/// vector, name each component once, and receive a source of exactly the selected width. The builder
/// enforces this while recording; validation repeats it so every consumer may assume the contract
/// instead of re-deriving it at each lowering boundary.
bool ValidateStageStores(const ProgramIR& program, const std::vector<IRStatement>& statements,
                         std::string* error) {
  for (size_t index = 0; index < statements.size(); ++index) {
    const auto& statement = statements[index];
    if (statement.kind != IRStatementKind::Assign &&
        statement.kind != IRStatementKind::StoreOutput &&
        statement.kind != IRStatementKind::StoreVarying) {
      continue;
    }
    if (statement.dst.base == INVALID_VALUE_ID || statement.dst.base >= program.values.size() ||
        statement.src == INVALID_VALUE_ID || statement.src >= program.values.size()) {
      *error =
          "store statement " + std::to_string(index) + " names a value the program does not carry";
      return false;
    }
    if (statement.kind == IRStatementKind::StoreVarying && statement.dst.swizzle.count != 0) {
      *error = "a varying store cannot write a component selection";
      return false;
    }
    std::string shapeError = {};
    if (!TypeCheckAssign(program.values[statement.dst.base].type, statement.dst.swizzle,
                         program.values[statement.src].type, &shapeError)) {
      *error = "store statement " + std::to_string(index) + " is not portable: " + shapeError;
      return false;
    }
  }
  return true;
}

/// Whether the value reaches, through its expression tree, any value the caller marks as
/// written. The walk spreads over the operands of every defining expression, so a header built
/// from several layers of arithmetic still finds the local underneath it.
bool ReachesWritten(const ProgramIR& program, ValueID value, const std::set<ValueID>& written,
                    std::set<ValueID>* visited) {
  if (value == INVALID_VALUE_ID || value >= program.values.size()) {
    return false;
  }
  if (!visited->insert(value).second) {
    return false;
  }
  if (written.count(value) != 0) {
    return true;
  }
  const auto& irValue = program.values[value];
  if (irValue.definingExpr == INVALID_EXPR_ID || irValue.definingExpr >= program.exprs.size()) {
    return false;
  }
  for (const auto argument : ExprArgs(program, program.exprs[irValue.definingExpr])) {
    if (ReachesWritten(program, argument, written, visited)) {
      return true;
    }
  }
  return false;
}

/// The loop headers resolve once, before their loops open (the text route prints the operands
/// into the for statement's own positions), so no header may reach a value its loop body
/// writes: a header that read one would run a different number of iterations per backend,
/// because the driver re-evaluates the printed header every iteration. The program is
/// rejected here so the backends never get to disagree. A value written before the loop opens
/// is free to reach the header, and a value the body writes is free inside the body.
/// A conditional statement's test reads one float for the greater-than-zero form and two values of
/// one non-matrix numeric type for every other form, the rule the builder applies when the
/// statement is recorded. The check runs here again so a hand-built program is held to it too.
bool ValidateConditionTest(const ProgramIR& program, const IRStatement& statement,
                           std::string* error) {
  const auto left = statement.src;
  if (left >= program.values.size()) {
    *error = "a conditional test reads an unknown value";
    return false;
  }
  if (statement.condOp == IRConditionOp::GreaterThanZero) {
    if (program.values[left].type != SLType::Float) {
      *error = "a greater-than-zero test must read one float value";
      return false;
    }
    return true;
  }
  const auto right = statement.condRight;
  if (right >= program.values.size()) {
    *error = "a conditional test reads an unknown value";
    return false;
  }
  return TypeCheckBranchTest(program.values[left].type, program.values[right].type, error);
}

bool ValidateStageLoopHeaders(const ProgramIR& program, const std::vector<IRStatement>& statements,
                              std::string* error) {
  struct OpenBlock {
    size_t index = 0;
    IRStatementKind kind = IRStatementKind::ForLoopBegin;
  };
  std::vector<OpenBlock> openBlocks = {};
  for (size_t index = 0; index < statements.size(); ++index) {
    const auto& statement = statements[index];
    if (statement.kind == IRStatementKind::IfBegin) {
      if (!ValidateConditionTest(program, statement, error)) {
        return false;
      }
      openBlocks.push_back({index, statement.kind});
      continue;
    }
    if (statement.kind == IRStatementKind::ForLoopBegin) {
      // The body planner and the printer index the loop's four value ids directly, so a hand-built
      // header that names a value outside the table would read or write past it.
      const ValueID operands[] = {statement.loopInit, statement.loopBound, statement.loopStep,
                                  statement.loopCounter};
      for (const auto operand : operands) {
        if (operand == INVALID_VALUE_ID || operand >= program.values.size()) {
          *error = "a for loop header names a value the program does not carry";
          return false;
        }
      }
      openBlocks.push_back({index, statement.kind});
      continue;
    }
    // A block closes against the innermost open one, so a loop and a branch can nest but never
    // cross: their statements would then print as two half-open ranges.
    if (statement.kind == IRStatementKind::IfEnd &&
        (openBlocks.empty() || openBlocks.back().kind != IRStatementKind::IfBegin)) {
      *error = "a branch end has no matching begin";
      return false;
    }
    if (statement.kind == IRStatementKind::IfEnd) {
      openBlocks.pop_back();
      continue;
    }
    if (statement.kind == IRStatementKind::ForLoopEnd &&
        (openBlocks.empty() || openBlocks.back().kind != IRStatementKind::ForLoopBegin)) {
      *error = "a for loop end has no matching begin";
      return false;
    }
    // A break leaves the innermost loop, so a branch inside a loop is a legal place for one.
    bool insideLoop = false;
    for (const auto& open : openBlocks) {
      insideLoop = insideLoop || open.kind == IRStatementKind::ForLoopBegin;
    }
    if (statement.kind == IRStatementKind::BreakWhen && !insideLoop) {
      *error = "a break has no open loop to leave";
      return false;
    }
    if (statement.kind == IRStatementKind::BreakWhen ||
        statement.kind == IRStatementKind::DiscardWhen) {
      if (!ValidateConditionTest(program, statement, error)) {
        return false;
      }
    }
    if (statement.kind != IRStatementKind::ForLoopEnd) {
      continue;
    }
    const auto beginIndex = openBlocks.back().index;
    openBlocks.pop_back();
    const auto& begin = statements[beginIndex];
    // An inner loop's body lies inside the outer one's span, so its writes count as the outer
    // body's too: an outer header may not reach what an inner body updates.
    std::set<ValueID> written = {};
    for (size_t body = beginIndex + 1; body < index; ++body) {
      const auto& bodyStatement = statements[body];
      if (bodyStatement.dst.base != INVALID_VALUE_ID) {
        written.insert(bodyStatement.dst.base);
      }
      // The counter is the loop's own state. The builder refuses a body store to it, so this is
      // the safety net for an emitter that reaches the printer without the builder.
      if (begin.loopCounter != INVALID_VALUE_ID && bodyStatement.dst.base == begin.loopCounter) {
        *error = "the loop body writes its own counter";
        return false;
      }
    }
    const ValueID operands[] = {begin.loopInit, begin.loopBound, begin.loopStep};
    for (const auto operand : operands) {
      std::set<ValueID> visited = {};
      if (!ReachesWritten(program, operand, written, &visited)) {
        continue;
      }
      const auto& value = program.values[operand];
      *error = "the loop header reads '" +
               (value.debugName.empty() ? std::to_string(operand) : value.debugName) +
               "' which the loop body writes, so the backends would run different iterations";
      return false;
    }
  }
  if (!openBlocks.empty()) {
    *error = openBlocks.back().kind == IRStatementKind::IfBegin
                 ? "a branch begin has no matching end"
                 : "a for loop begin has no matching end";
    return false;
  }
  return true;
}

/// Both stage lists are validated: each carries its own balanced set of loop and branch markers.
bool ValidateLoopHeaders(const ProgramIR& program, std::string* error) {
  return ValidateStageLoopHeaders(program, program.vertexStatements, error) &&
         ValidateStageLoopHeaders(program, program.fragmentStatements, error);
}

}  // namespace

bool ValidateProgramIR(const ProgramIR& program, std::string* error) {
  if (error == nullptr) {
    return false;
  }
  error->clear();
  // A fragment stage that carries statements but never writes the color output assembles into a
  // draw that produces nothing, and no later pass can tell that apart from an intended no-op. A
  // stage with no statements at all is a vertex-only program, which stays legal. Only the program
  // as a whole can answer this, so it lives here rather than in the builder. The vertex position
  // keeps its per-backend check: a fragment-only test program has no reason to carry one.
  bool writesColor = false;
  const auto& fragmentStatements = program.fragmentStatements;
  const bool hasFragmentStatement = !fragmentStatements.empty();
  for (const auto& statement : fragmentStatements) {
    if (statement.kind == IRStatementKind::StoreOutput &&
        statement.dst.base < program.values.size() &&
        program.values[statement.dst.base].role == IRStageRole::FragmentOutput) {
      writesColor = true;
    }
  }
  if (hasFragmentStatement && !writesColor) {
    *error = "the fragment stage never stores the color output";
    return false;
  }
  if (!ValidateInterface(program.interface, error)) {
    return false;
  }
  if (!ValidateValueTypes(program, error)) {
    return false;
  }
  if (!ValidateStageStores(program, program.vertexStatements, error) ||
      !ValidateStageStores(program, program.fragmentStatements, error)) {
    return false;
  }
  return ValidateLoopHeaders(program, error);
}

}  // namespace tgfx
