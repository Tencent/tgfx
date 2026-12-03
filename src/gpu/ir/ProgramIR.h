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

enum class TiledReadFlag : uint32_t {
  None = 0,
  RepeatX = 1 << 1,
  RepeatY = 1 << 2,
  BorderLinearX = 1 << 3,
  BorderLinearY = 1 << 4,
  BorderNearestX = 1 << 5,
  BorderNearestY = 1 << 6,
};

constexpr uint32_t TiledFlags(TiledReadFlag flag) {
  return static_cast<uint32_t>(flag);
}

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
constexpr uint32_t NO_SCOPE = 0xFFFFFFFFu;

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

enum class IRExprKind : uint8_t {
  ConstantFloat,
  ConstantInt,
  Swizzle,
  Construct,
  Binary,
  Call,
  TextureSample,
  Builtin,
  Convert,
  Index,
  /// The expression carries no payload. Only a hand-built or corrupted table reaches this, and the
  /// verifier rejects it; no builder path produces it.
  Invalid,
};

/// A component selection: up to four component indices (0 = x/r … 3 = w/a) and their count. A
/// value of 4 marks a component the construction must reject.
struct SwizzleMask {
  uint8_t components[4] = {0, 0, 0, 0};
  uint8_t count = 0;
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

/// One typed expression. Values are always referenced by ValueID; the constant payload is kept as
/// IEEE-754 bits so text backends cannot lose precision before they format it.
// ---- The per-kind payloads: each expression kind carries its operands and only its own facts.
// ----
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

/// The sampling facts a texture read carries; the sampler and the coordinate are its operands.
struct SampleData {
  std::vector<ValueID> args = {};
  SLType samplerType = SLType::Void;
  int32_t swizzleCode = -1;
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

struct IRExpr {
  ExprID id = INVALID_EXPR_ID;
  SLType type = SLType::Void;

  /// The single carrier of the expression: its operands live in the payload, so no fact is kept
  /// twice. The kind is derived from the payload through ExprTag, so a tag cannot disagree with
  /// the operands the payload holds.
  std::variant<std::monostate, FloatConstantData, IntConstantData, SwizzleData, ConstructData,
               BinaryData, CallData, SampleData, BuiltinData, ConvertData, IndexData>
      data = {};
};

/// The kind an expression carries, derived from its payload. A malformed table reports Invalid
/// instead of a wrong kind.
inline IRExprKind ExprTag(const IRExpr& expr) {
  if (std::holds_alternative<FloatConstantData>(expr.data)) {
    return IRExprKind::ConstantFloat;
  }
  if (std::holds_alternative<IntConstantData>(expr.data)) {
    return IRExprKind::ConstantInt;
  }
  if (std::holds_alternative<SwizzleData>(expr.data)) {
    return IRExprKind::Swizzle;
  }
  if (std::holds_alternative<ConstructData>(expr.data)) {
    return IRExprKind::Construct;
  }
  if (std::holds_alternative<BinaryData>(expr.data)) {
    return IRExprKind::Binary;
  }
  if (std::holds_alternative<CallData>(expr.data)) {
    return IRExprKind::Call;
  }
  if (std::holds_alternative<SampleData>(expr.data)) {
    return IRExprKind::TextureSample;
  }
  if (std::holds_alternative<BuiltinData>(expr.data)) {
    return IRExprKind::Builtin;
  }
  if (std::holds_alternative<ConvertData>(expr.data)) {
    return IRExprKind::Convert;
  }
  if (std::holds_alternative<IndexData>(expr.data)) {
    return IRExprKind::Index;
  }
  return IRExprKind::Invalid;
}

/// The operand list of an expression, whichever payload kind carries it. A constant or a builtin
/// has none.
template <typename T>
const std::vector<ValueID>* ArgsOf(const IRExpr& expr) {
  const auto* payload = std::get_if<T>(&expr.data);
  return payload != nullptr ? &payload->args : nullptr;
}

inline const std::vector<ValueID>& ExprArgs(const IRExpr& expr) {
  if (const auto* args = ArgsOf<SwizzleData>(expr)) {
    return *args;
  }
  if (const auto* args = ArgsOf<ConstructData>(expr)) {
    return *args;
  }
  if (const auto* args = ArgsOf<BinaryData>(expr)) {
    return *args;
  }
  if (const auto* args = ArgsOf<CallData>(expr)) {
    return *args;
  }
  if (const auto* args = ArgsOf<SampleData>(expr)) {
    return *args;
  }
  if (const auto* args = ArgsOf<ConvertData>(expr)) {
    return *args;
  }
  if (const auto* args = ArgsOf<IndexData>(expr)) {
    return *args;
  }
  static const std::vector<ValueID> kNoOperands = {};
  return kNoOperands;
}

/// The kind-specific payload of an expression, or null when the expression is not that kind. The
/// no-exception Android build forbids std::get, so every consumer goes through this pointer check.
template <typename T>
const T* ExprData(const IRExpr& expr) {
  return std::get_if<T>(&expr.data);
}

/// The mutable counterpart, for the two spots that rebuild a constant in place.
template <typename T>
T* ExprData(IRExpr& expr) {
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
  ValueID src = INVALID_EXPR_ID;
  /// ForLoopBegin: init, bound (counter <= bound), step, and the counter value the body reads.
  /// The counter is one IR value, so its printed name lives on that value and no statement field
  /// repeats it.
  ValueID loopInit = INVALID_VALUE_ID;
  ValueID loopBound = INVALID_VALUE_ID;
  ValueID loopStep = INVALID_VALUE_ID;
  ValueID loopCounter = INVALID_VALUE_ID;
};

enum class BindingKind : uint8_t {
  Attribute,
  Varying,
  UniformBuffer,
  Sampler,
};

struct ResourceBinding {
  BindingKind kind = BindingKind::UniformBuffer;
  uint32_t set = 0;
  uint32_t binding = 0;
  uint32_t location = 0;
  ShaderStage stage = ShaderStage::Fragment;
  SLType type = SLType::Void;
  Precision precision = Precision::Default;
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
  std::vector<ResourceBinding> bindings = {};
};

/// The backend-neutral program representation. Values are SSA, expressions only refer to earlier
/// values, and statements preserve the FP tree's emission order.
struct ProgramIR {
  InterfaceIR interface = {};
  std::vector<IRValue> values = {};
  std::vector<IRExpr> exprs = {};
  std::vector<IRStatement> statements = {};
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
