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

#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "gpu/SLType.h"
#include "gpu/ir/OperatorManifest.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {

using ValueID = uint32_t;
constexpr ValueID INVALID_VALUE_ID = static_cast<ValueID>(-1);

using ExprID = uint32_t;

constexpr ExprID INVALID_EXPR_ID = static_cast<ExprID>(-1);

enum class Precision : uint8_t {
  Default,
  Medium,
  High,
};

/// The owner of a uniform that no processor registered (RTAdjust and other program-level values).
inline constexpr uint32_t NO_UNIFORM_OWNER = 0xFFFFFFFFu;

enum class IRValueKind : uint8_t {
  Constant,
  Attribute,
  Varying,
  Uniform,
  Sampler,
  Local,
  Expr,
};

/// One SSA value. The debug name is only a printing aid; the ID and type are the semantics.
/// The structural role a value plays in its stage. A role is a fact about the program the
/// printers and the backend builders decide on (the clip-space output, the fetched destination
/// color); the value's name stays a printing aid and never carries a decision.
enum class IRStageRole : uint8_t {
  None = 0,
  /// The clip-space position the vertex stage stores ("gl_Position").
  VertexPosition,
  /// The framebuffer-fetched destination color an advanced blend reads ("tgfx_FragColor").
  DestinationColor,
  /// The color output the fragment stage stores to the framebuffer: the render target's write
  /// swizzle applies to it and to nothing else.
  FragmentOutput,
};

/// The scope of a value created outside every loop: the function body.
inline constexpr uint32_t NO_SCOPE = 0xFFFFFFFFu;

struct IRValue {
  ValueID id = INVALID_VALUE_ID;
  SLType type = SLType::Void;
  Precision precision = Precision::Default;
  IRValueKind kind = IRValueKind::Local;
  /// The stage whose emitter created this value. Interface values serve both stages; a Local or
  /// Expr belongs to exactly one, and a cross-stage read is a construction error.
  ShaderStage stage = ShaderStage::Fragment;
  ExprID definingExpr = INVALID_EXPR_ID;
  std::string debugName = {};
  IRStageRole role = IRStageRole::None;
  /// The innermost loop that was open when the value was created, as the index of its
  /// ForLoopBegin statement; NO_SCOPE outside every loop. Loops nest properly, so the innermost
  /// open loop decides whether every enclosing one is still open. A Local or Expr is readable only
  /// inside that loop; interface values and constants carry no storage and ignore this.
  uint32_t scope = NO_SCOPE;
};

/// Whether the value has no storage of its own: interface resources and constants are readable
/// from either stage and from any loop, so the stage and scope rules skip them.
inline bool HasNoStorage(const IRValue& value) {
  switch (value.kind) {
    case IRValueKind::Attribute:
    case IRValueKind::Varying:
    case IRValueKind::Uniform:
    case IRValueKind::Sampler:
    case IRValueKind::Constant:
      return true;
    case IRValueKind::Local:
    case IRValueKind::Expr:
      return false;
  }
  return false;
}

enum class IRBinaryOp : uint8_t {
  Add,
  Sub,
  Mul,
  Div,
  Min,
  Max,
};

/// The builtin symbols the IR reads. An enum keeps arbitrary strings out of the graph: a printer
/// spells each entry for its language, and a new builtin is one enumerated case.
enum class IRBuiltin : uint8_t {
  FragCoord = 0,
};

/// A component selection: up to four component indices (0 = x/r … 3 = w/a) and their count. A
/// value of 4 marks a component the construction must reject.
struct SwizzleMask {
  uint8_t components[4] = {0, 0, 0, 0};
  uint8_t count = 0;

  /// The masks the named selections carry. They are constexpr, so a typed `.xy()` builds its node
  /// from a constant and the spelling never round-trips through a string at runtime.
  static constexpr SwizzleMask X() {
    return {{0, 0, 0, 0}, 1};
  }
  static constexpr SwizzleMask Y() {
    return {{1, 0, 0, 0}, 1};
  }
  static constexpr SwizzleMask Z() {
    return {{2, 0, 0, 0}, 1};
  }
  static constexpr SwizzleMask W() {
    return {{3, 0, 0, 0}, 1};
  }
  static constexpr SwizzleMask XY() {
    return {{0, 1, 0, 0}, 2};
  }
  static constexpr SwizzleMask ZW() {
    return {{2, 3, 0, 0}, 2};
  }
  static constexpr SwizzleMask XYZ() {
    return {{0, 1, 2, 0}, 3};
  }
  static constexpr SwizzleMask XYZW() {
    return {{0, 1, 2, 3}, 4};
  }
  static constexpr SwizzleMask RGB() {
    return {{0, 1, 2, 0}, 3};
  }
  static constexpr SwizzleMask AAAA() {
    return {{3, 3, 3, 3}, 4};
  }
  static constexpr SwizzleMask RRRR() {
    return {{0, 0, 0, 0}, 4};
  }
};

/// The spelling of a component selection ("xyzw" / "rgba"): the languages share it, so a printed
/// expression never re-parses the mask.
inline std::string SwizzleText(const SwizzleMask& mask) {
  std::string text = {};
  for (size_t index = 0; index < mask.count; ++index) {
    switch (mask.components[index]) {
      case 0:
        text += 'x';
        break;
      case 1:
        text += 'y';
        break;
      case 2:
        text += 'z';
        break;
      case 3:
        text += 'w';
        break;
      default:
        break;
    }
  }
  return text;
}

// ---- The per-kind payloads: each expression kind carries its operands and only its own facts.
// ----
// Values are always referenced by ValueID; the constant payload keeps IEEE-754 bits so a text
// backend cannot lose precision before it formats them.
/// The bit pattern of a float constant (FloatBits of the value). The float and int constants are
/// separate payload types so the expression kind follows from the payload alone.
struct FloatConstantData {
  uint32_t bits = 0;
};

/// The bit pattern of an int constant (the integer itself).
struct IntConstantData {
  uint32_t bits = 0;
};

/// The component selection over its single operand.
struct SwizzleData {
  std::vector<ValueID> args = {};
  SwizzleMask mask = {};
};

/// The constructed vector's component operands.
struct ConstructData {
  std::vector<ValueID> args = {};
};

/// The binary operator and its two operands, left then right.
struct BinaryData {
  IRBinaryOp op = IRBinaryOp::Add;
  std::vector<ValueID> args = {};
};

/// The operator a call invokes and the arguments it passes, in declaration order.
struct CallData {
  OperatorID op = INVALID_OPERATOR_ID;
  std::vector<ValueID> args = {};
};

/// The sampling facts a texture read carries; the sampler and the coordinate are its operands. The
/// channel selection a read applies is an ordinary swizzle expression on top of the sample, so no
/// read-specific code travels with the node.
struct SampleData {
  std::vector<ValueID> args = {};
  SLType samplerType = SLType::Void;
};

/// The built-in a built-in expression names.
struct BuiltinData {
  IRBuiltin builtin = IRBuiltin::FragCoord;
};

/// The conversion's single operand.
struct ConvertData {
  std::vector<ValueID> args = {};
};

/// One element of an array: the array value and the element index, in that order. The index is a
/// value so a loop counter can address an element, and the element type comes from the array
/// declaration instead of a spelling such as "arrayName[3]".
struct IndexData {
  std::vector<ValueID> args = {};
};

/// One payload type per expression kind. An expression always carries exactly one, so there is no
/// empty expression and no kind stored beside the payload.
using ExprPayload =
    std::variant<FloatConstantData, IntConstantData, SwizzleData, ConstructData, BinaryData,
                 CallData, SampleData, BuiltinData, ConvertData, IndexData>;

struct IRExpr {
  IRExpr(SLType exprType, ExprPayload payload) : type(exprType), data(std::move(payload)) {
  }

  ExprID id = INVALID_EXPR_ID;
  SLType type = SLType::Void;

  /// The single carrier of the expression: its operands live in the payload, so no fact is kept
  /// twice. The payload's type is the expression's kind.
  ExprPayload data;
};

/// Passes the expression's payload to the handler. The handler takes the payload types it serves
/// (one overload per type, or a template); a payload type it cannot take fails the compile, so a
/// new expression kind cannot slip past a consumer unnoticed.
template <typename Handler>
decltype(auto) VisitExpr(const IRExpr& expr, Handler&& handler) {
  return std::visit(std::forward<Handler>(handler), expr.data);
}

/// Whether a payload type carries an operand list.
template <typename T, typename = void>
struct HasOperands : std::false_type {};

/// Only a payload whose operand list is exactly the shared type counts: ExprArgs returns that
/// list by reference, so a payload carrying any other args type would silently bind a temporary.
template <typename T>
struct HasOperands<T, std::void_t<decltype(std::declval<const T&>().args)>>
    : std::is_same<decltype(std::declval<const T&>().args), std::vector<ValueID>> {};

/// The operand list of an expression, whichever payload kind carries it. A constant or a builtin
/// has none.
// ExprPayload carries exactly ten payload types. OperandList decides by the presence of an args
// member rather than by the exhaustive visitor, so a new payload would silently read as
// operand-less; the assert makes the addition a compile error until this trait is revisited.
static_assert(std::variant_size_v<ExprPayload> == 10,
              "a new expression payload must be reflected in OperandList");

struct OperandList {
  template <typename T>
  const std::vector<ValueID>& operator()(const T& payload) const {
    if constexpr (HasOperands<T>::value) {
      return payload.args;
    } else {
      static const std::vector<ValueID> NO_OPERANDS = {};
      return NO_OPERANDS;
    }
  }
};

inline const std::vector<ValueID>& ExprArgs(const IRExpr& expr) {
  return std::visit(OperandList{}, expr.data);
}

/// The kind-specific payload of an expression, or null when the expression is not that kind. The
/// no-exception Android build forbids std::get, so every consumer goes through this pointer check.
template <typename T>
const T* ExprData(const IRExpr& expr) {
  return std::get_if<T>(&expr.data);
}

/// A destination value, optionally narrowed to a swizzle such as yuv.x.
struct LValue {
  ValueID base = INVALID_VALUE_ID;
  std::string swizzle = {};
};

enum class IRStatementKind : uint8_t {
  Assign,
  StoreOutput,
  /// Discard: src holds the premultiplied source; a fully transparent one (rgb all <= 0) kills
  /// the pixel, matching the text route's zero-coverage early-out.
  Discard,
  StoreVarying,
  ForLoopBegin,
  ForLoopEnd,
};

struct IRStatement {
  IRStatementKind kind = IRStatementKind::Assign;
  /// The stage whose emitter created the statement; the two stage bodies interleave in one list
  /// so the printers and validators walk a single sequence.
  ShaderStage stage = ShaderStage::Fragment;
  LValue dst = {};
  ValueID src = INVALID_VALUE_ID;
  /// ForLoopBegin: init, bound (counter <= bound), step, and the counter value the body reads.
  /// The counter is one IR value, so its printed name lives on that value and no statement field
  /// repeats it. The three header operands resolve once, before the loop opens — the text route
  /// prints them into the for statement's own positions — so none of them may reach a value the
  /// loop body writes: ValidateProgramIR rejects such a program, because the backends would
  /// otherwise run a different number of iterations.
  ValueID loopInit = INVALID_VALUE_ID;
  ValueID loopBound = INVALID_VALUE_ID;
  ValueID loopStep = INVALID_VALUE_ID;
  ValueID loopCounter = INVALID_VALUE_ID;
};

struct AttributeIR {
  std::string name = {};
  SLType type = SLType::Void;
  Precision precision = Precision::Default;
  uint32_t location = 0;
  /// The IR value this declaration owns. Readers resolve a declaration by this id; the name is
  /// only the spelling the shader prints.
  ValueID value = INVALID_VALUE_ID;
};

struct VaryingIR {
  std::string name = {};
  SLType type = SLType::Void;
  Precision precision = Precision::Default;
  uint32_t location = 0;
  bool flat = false;
  /// The IR value both stages read and write; see AttributeIR::value.
  ValueID value = INVALID_VALUE_ID;
};

struct UniformIR {
  std::string name = {};
  SLType type = SLType::Void;
  Precision precision = Precision::Default;
  ShaderStage stage = ShaderStage::Fragment;
  uint32_t count = 1;
  uint32_t binding = 0;
  /// std140 offsets and sizes, assigned once by ProgramIRBuilder::AddUniform.
  uint32_t offset = 0;
  uint32_t size = 0;
  uint32_t arrayStride = 0;
  /// The upload key (the processor's base name without the mangled suffix) and the processor
  /// index that owns it; NO_UNIFORM_OWNER for program-level uniforms such as RTAdjust.
  std::string baseName = {};
  uint32_t owner = NO_UNIFORM_OWNER;
  /// The IR value this declaration owns; see AttributeIR::value.
  ValueID value = INVALID_VALUE_ID;
};

struct UniformBlockIR {
  ShaderStage stage = ShaderStage::Fragment;
  uint32_t binding = 0;
  uint32_t size = 0;
  std::string name = {};
};

struct SamplerIR {
  std::string name = {};
  SLType type = SLType::Void;
  uint32_t binding = 0;
  /// The IR value this declaration owns; see AttributeIR::value.
  ValueID value = INVALID_VALUE_ID;
};

struct InterfaceIR {
  std::vector<AttributeIR> attributes = {};
  std::vector<VaryingIR> varyings = {};
  std::vector<UniformIR> uniforms = {};
  std::vector<UniformBlockIR> uniformBlocks = {};
  std::vector<SamplerIR> samplers = {};
};

/// The backend-neutral program representation. Values are SSA, expressions only refer to earlier
/// values, and statements preserve the FP tree's emission order.
///
/// An expression value that two or more statements read is evaluated once, at its first reader:
/// the text route declares a local there and the SPIR-V route caches the instruction's result id.
/// A later Assign to a value the expression read does not re-evaluate it, so an emission that
/// wants a fresh reading builds a new expression instead.
///
/// ProgramIRBuilder is the only producer: the default constructor is private and copying is
/// deleted, so no caller can assemble a program whose SSA links, interface layout or statement
/// order were never checked at construction, nor fork a validated one and edit its statements.
/// The members stay public because every consumer only reads them.
struct ProgramIR {
  InterfaceIR interface = {};
  std::vector<IRValue> values = {};
  std::vector<IRExpr> exprs = {};
  std::vector<IRStatement> statements = {};

 private:
  friend class ProgramIRBuilder;
  ProgramIR() = default;
  ProgramIR(const ProgramIR&) = delete;
  ProgramIR& operator=(const ProgramIR&) = delete;
};

/// Returns the IEEE-754 binary32 bits of a float, without a double round-trip.
uint32_t FloatBits(float value);

/// Whether the vertex statements store the clip-space position.
inline bool WritesVertexPosition(const ProgramIR& program) {
  for (const auto& statement : program.statements) {
    if (statement.stage != ShaderStage::Vertex) {
      continue;
    }
    if (statement.kind == IRStatementKind::StoreOutput &&
        statement.dst.base < program.values.size() &&
        program.values[statement.dst.base].role == IRStageRole::VertexPosition) {
      return true;
    }
  }
  return false;
}

/// Whether any expression argument or statement source reads the fetched destination color.
inline bool ReadsDestinationColor(const ProgramIR& program) {
  for (const auto& expr : program.exprs) {
    for (const auto arg : ExprArgs(expr)) {
      if (arg < program.values.size() &&
          program.values[arg].role == IRStageRole::DestinationColor) {
        return true;
      }
    }
  }
  for (const auto& statement : program.statements) {
    if (statement.src < program.values.size() &&
        program.values[statement.src].role == IRStageRole::DestinationColor) {
      return true;
    }
  }
  return false;
}

}  // namespace tgfx
