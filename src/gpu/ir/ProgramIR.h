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
  /// The clip-space position the vertex stage stores (VERTEX_POSITION_NAME).
  VertexPosition,
  /// The framebuffer-fetched destination color an advanced blend reads ("tgfx_FragColor").
  DestinationColor,
  /// The color output the fragment stage stores to the framebuffer: the render target's write
  /// swizzle applies to it and to nothing else.
  FragmentOutput,
};

/// The debug name the vertex position target carries: GLSL prints it as the stage output, and the
/// SPIR-V builder names the BuiltIn position variable after it. The languages that keep the
/// position in their own stage output spell their own target through TextDialect::positionTarget.
inline constexpr char VERTEX_POSITION_NAME[] = "gl_Position";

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
  /// The innermost block that was open when the value was created (a loop or a branch), as the
  /// index of the statement that opens it; NO_SCOPE outside every block. Blocks nest properly, so
  /// the innermost open block decides whether every enclosing one is still open. A Local or Expr is
  /// readable only inside that block; interface values and constants carry no storage and ignore
  /// this.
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
// backend cannot lose precision before it formats them. The fixed-arity kinds carry their
// operands inline — no allocation, no indirection — while the two variadic kinds spell their
// operands once into the program's operand pool and carry a slice of it.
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
  ValueID source = INVALID_VALUE_ID;
  SwizzleMask mask = {};
};

/// The constructed vector's operand slice, held in the program's operand pool.
struct ConstructData {
  uint32_t poolOffset = 0;
  uint8_t count = 0;
};

/// The binary operator and its two operands, left then right.
struct BinaryData {
  IRBinaryOp op = IRBinaryOp::Add;
  ValueID args[2] = {INVALID_VALUE_ID, INVALID_VALUE_ID};
};

/// The operator a call invokes and its argument slice in the program's operand pool, in
/// declaration order.
struct CallData {
  OperatorID op = INVALID_OPERATOR_ID;
  uint32_t poolOffset = 0;
  uint8_t count = 0;
};

/// The sampling facts a texture read carries; the sampler and the coordinate are its operands. The
/// channel selection a read applies is an ordinary swizzle expression on top of the sample, so no
/// read-specific code travels with the node.
struct SampleData {
  ValueID args[2] = {INVALID_VALUE_ID, INVALID_VALUE_ID};
  SLType samplerType = SLType::Void;
};

/// The built-in a built-in expression names.
struct BuiltinData {
  IRBuiltin builtin = IRBuiltin::FragCoord;
};

/// The conversion's single operand.
struct ConvertData {
  ValueID source = INVALID_VALUE_ID;
};

/// One element of an array: the array value and the element index, in that order. The index is a
/// value so a loop counter can address an element, and the element type comes from the array
/// declaration instead of a spelling such as "arrayName[3]".
struct IndexData {
  ValueID args[2] = {INVALID_VALUE_ID, INVALID_VALUE_ID};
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

/// The kind-specific payload of an expression, or null when the expression is not that kind. The
/// no-exception Android build forbids std::get, so every consumer goes through this pointer check.
template <typename T>
const T* ExprData(const IRExpr& expr) {
  return std::get_if<T>(&expr.data);
}

/// A destination value, optionally narrowed to a component selection such as yuv.x. An empty
/// mask (count == 0) writes the whole value.
struct LValue {
  ValueID base = INVALID_VALUE_ID;
  SwizzleMask swizzle = {};
};

enum class IRStatementKind : uint8_t {
  Assign,
  StoreOutput,
  /// Discard: src holds the premultiplied source; a fully transparent one (rgb all <= 0) kills
  /// the pixel, matching the text route's zero-coverage early-out.
  Discard,
  /// DiscardWhen: the test (see IRConditionOp) kills the pixel; a greater-than-zero test reads src
  /// alone, and a two-operand test compares src with condRight.
  DiscardWhen,
  /// BreakWhen: the same test leaves the innermost open loop.
  BreakWhen,
  StoreVarying,
  ForLoopBegin,
  ForLoopEnd,
  /// IfBegin: the statements up to the matching IfEnd run when the condition holds, and are
  /// skipped otherwise. A value created inside the branch is readable only inside it, the way a
  /// value created inside a loop is; a value created before it may be assigned inside and read
  /// after. There is no else: an emitter that needs one opens a second branch on the negated
  /// condition.
  IfBegin,
  IfEnd,
};

/// The test a conditional statement makes. GreaterThanZero reads src alone, the form every
/// conditional statement has always taken. Every other form reads src and condRight, which must
/// share one numeric type; Equal and NotEqual are each other's negation, so an emitter can always
/// open a branch on the opposite test. The test lives on the statement rather than in a value
/// because the IR has no boolean type, and a conditional statement is the only place the result is
/// consumed.
enum class IRConditionOp : uint8_t {
  GreaterThanZero,
  Equal,
  NotEqual,
  LessEqual,
};

struct IRStatement {
  IRStatementKind kind = IRStatementKind::Assign;
  LValue dst = {};
  ValueID src = INVALID_VALUE_ID;
  /// IfBegin: the test the branch makes on src (and condRight for NotEqual).
  IRConditionOp condOp = IRConditionOp::GreaterThanZero;
  ValueID condRight = INVALID_VALUE_ID;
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
  /// The operand slices of the variadic expressions (Construct, Call), appended once as the
  /// expressions are built; the fixed-arity kinds keep their operands inline instead.
  std::vector<ValueID> operandPool = {};
  /// The two stage bodies, one list each. A statement's stage is the list it lives in, so no
  /// consumer filters by a field and no begin/end pair can straddle the two lists.
  std::vector<IRStatement> vertexStatements = {};
  std::vector<IRStatement> fragmentStatements = {};

  /// The list the stage appends to. The builder is the only caller.
  std::vector<IRStatement>& StatementsOf(ShaderStage stage) {
    return stage == ShaderStage::Vertex ? vertexStatements : fragmentStatements;
  }

  const std::vector<IRStatement>& StatementsOf(ShaderStage stage) const {
    return stage == ShaderStage::Vertex ? vertexStatements : fragmentStatements;
  }

 private:
  friend class ProgramIRBuilder;
  ProgramIR() = default;
  ProgramIR(const ProgramIR&) = delete;
  ProgramIR& operator=(const ProgramIR&) = delete;
};

/// The operands of one expression: a borrowed view into the payload or the program's operand
/// pool, never a copy.
class ExprArgView {
 public:
  ExprArgView() = default;

  ExprArgView(const ValueID* data, size_t count) : data_(data), count_(count) {
  }

  const ValueID* begin() const {
    return data_;
  }

  const ValueID* end() const {
    return data_ + count_;
  }

  bool empty() const {
    return count_ == 0;
  }

  size_t size() const {
    return count_;
  }

  ValueID operator[](size_t index) const {
    return data_[index];
  }

 private:
  const ValueID* data_ = nullptr;
  size_t count_ = 0;
};

// A payload type without an overload below resolves to this deleted template, so a new expression
// kind cannot slip past a consumer unnoticed.
template <typename T>
ExprArgView PayloadArgs(const ProgramIR&, const T&) = delete;

inline ExprArgView PayloadArgs(const ProgramIR&, const FloatConstantData&) {
  return {};
}

inline ExprArgView PayloadArgs(const ProgramIR&, const IntConstantData&) {
  return {};
}

inline ExprArgView PayloadArgs(const ProgramIR&, const BuiltinData&) {
  return {};
}

inline ExprArgView PayloadArgs(const ProgramIR&, const SwizzleData& payload) {
  return {&payload.source, 1};
}

inline ExprArgView PayloadArgs(const ProgramIR&, const ConvertData& payload) {
  return {&payload.source, 1};
}

inline ExprArgView PayloadArgs(const ProgramIR&, const BinaryData& payload) {
  return {payload.args, 2};
}

inline ExprArgView PayloadArgs(const ProgramIR&, const SampleData& payload) {
  return {payload.args, 2};
}

inline ExprArgView PayloadArgs(const ProgramIR&, const IndexData& payload) {
  return {payload.args, 2};
}

inline ExprArgView PayloadArgs(const ProgramIR& program, const ConstructData& payload) {
  return {program.operandPool.data() + payload.poolOffset, payload.count};
}

inline ExprArgView PayloadArgs(const ProgramIR& program, const CallData& payload) {
  return {program.operandPool.data() + payload.poolOffset, payload.count};
}

/// The operand walk every consumer shares, whichever payload kind carries the operands: a
/// constant or a builtin view is empty.
struct ArgViewVisitor {
  const ProgramIR& program;

  template <typename T>
  ExprArgView operator()(const T& payload) const {
    return PayloadArgs(program, payload);
  }
};

inline ExprArgView ExprArgs(const ProgramIR& program, const IRExpr& expr) {
  return VisitExpr(expr, ArgViewVisitor{program});
}

/// Returns the IEEE-754 binary32 bits of a float, without a double round-trip.
uint32_t FloatBits(float value);

/// Whether the vertex statements store the clip-space position.
inline bool WritesVertexPosition(const ProgramIR& program) {
  for (const auto& statement : program.vertexStatements) {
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
    for (const auto arg : ExprArgs(program, expr)) {
      if (arg < program.values.size() &&
          program.values[arg].role == IRStageRole::DestinationColor) {
        return true;
      }
    }
  }
  for (const auto& statement : program.fragmentStatements) {
    if (statement.src < program.values.size() &&
        program.values[statement.src].role == IRStageRole::DestinationColor) {
      return true;
    }
  }
  return false;
}

}  // namespace tgfx
