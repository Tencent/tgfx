/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License");
//  you may not use this file except in compliance with the License.
//  You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied.  see the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "gpu/SLType.h"
#include "gpu/ir/OperatorManifest.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {

/// Records why a program cannot be built and returns false, so a caller writes
/// `return Fail(error, "...")`. A null error still fails the check. Every layer that reports a
/// reason shares this one function; only the entry point of a build writes the reason to the log.
inline bool Fail(std::string* error, std::string message) {
  if (error != nullptr) {
    *error = std::move(message);
  }
  return false;
}

using ValueID = uint32_t;
constexpr ValueID INVALID_VALUE_ID = static_cast<ValueID>(-1);

constexpr uint32_t INVALID_NODE = 0xFFFFFFFFu;

/// The precision a value declares. Default leaves the choice to the language (the file-level
/// qualifier on GLSL, the type itself everywhere else); High spells the language's highest
/// qualifier where it carries one. Every builder site records High, and Default is only the unset
/// value of the interface declarations.
enum class Precision : uint8_t {
  Default,
  High,
};

/// The owner of a uniform that no processor registered (RTAdjust and other program-level values).
inline constexpr uint32_t NO_UNIFORM_OWNER = 0xFFFFFFFFu;

enum class IRBinaryOp : uint8_t {
  Add,
  Sub,
  Mul,
  Div,
  Min,
  Max,
  /// The integer remainder, whose sign follows the dividend: the way every text language spells %.
  Rem,
  /// The integer bit operations and shifts, spelled the same way in every text language. A right
  /// shift keeps the sign.
  BitAnd,
  BitOr,
  BitXor,
  ShiftLeft,
  ShiftRight,
};

/// The math a node computes. Every form but the two-argument arctangent reads one operand, and
/// every form but the matrix narrowing reads a float scalar or vector and keeps its type: a vector
/// is computed component by component, the way the GLSL builtins are defined.
/// The comparison a Compare node makes. Every backend spells them the same way.
enum class IRCompareOp : uint8_t {
  Equal,
  NotEqual,
  Less,
  LessEqual,
  Greater,
  GreaterEqual,
};

/// The connective a Logical node applies.
enum class IRLogicalOp : uint8_t {
  Not,
  And,
  Or,
};

enum class IRMathOp : uint8_t {
  Negate,
  Floor,
  Sqrt,
  Cos,
  Sin,
  Atan2,
  Mat3FromMat4,
  Exp,
  Exp2,
  Log,
  Log2,
  InverseSqrt,
  Tan,
  Asin,
  Acos,
  Atan,
  /// A base raised to an exponent: pow(x, y).
  Pow,
  /// The bounded ramp the languages spell smoothstep(e0, e1, x).
  SmoothStep,
  /// The blend the languages spell mix(x, y, w), with a scalar or matching weight.
  Mix,
};

/// The builtin symbols the IR reads. An enum keeps arbitrary strings out of the graph: a printer
/// spells each entry for its language, and a new builtin is one enumerated case.
/// The derivative a Derivative node takes.
enum class IRDerivativeOp : uint8_t {
  Dx,
  Dy,
  Fwidth,
};

enum class IRBuiltin : uint8_t {
  FragCoord = 0,
};

/// The test a conditional node makes. GreaterThanZero reads src alone; every other form reads src
/// and a second operand of one non-matrix numeric type. The IR has no boolean value, so the test
/// lives on the node that consumes it.
enum class IRConditionOp : uint8_t {
  GreaterThanZero,
  Equal,
  NotEqual,
  LessEqual,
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

/// Packs a mask into one word for a Swizzle node's `aux` field.
inline uint32_t PackSwizzleMask(const SwizzleMask& mask) {
  uint32_t packed = mask.count;
  for (size_t index = 0; index < 4; ++index) {
    packed |= static_cast<uint32_t>(mask.components[index] & 0x3u) << (8 + index * 2);
  }
  return packed;
}

inline SwizzleMask UnpackSwizzleMask(uint32_t packed) {
  SwizzleMask mask = {};
  mask.count = static_cast<uint8_t>(packed & 0xFFu);
  for (size_t index = 0; index < 4; ++index) {
    mask.components[index] = static_cast<uint8_t>((packed >> (8 + index * 2)) & 0x3u);
  }
  return mask;
}

/// Where a value is defined. Interface values live in the declaration tables; every other value is
/// the result of exactly one node, so no value carries storage of its own.
enum class IRValueKind : uint8_t {
  Attribute,
  Varying,
  Uniform,
  Sampler,
  Node,
};

/// The scope of a value created outside every branch and loop.
inline constexpr uint32_t NO_SCOPE = 0xFFFFFFFFu;

/// One value of the program. A value has exactly one definition: an interface declaration or a
/// node of its stage's list. Nothing here is storage, so a value can never be written twice.
struct IRValue {
  SLType type = SLType::Void;
  Precision precision = Precision::Default;
  IRValueKind kind = IRValueKind::Node;
  /// Node results: the node that defines the value, in its stage's list.
  uint32_t node = INVALID_NODE;
  /// The stage whose list defines the value.
  ShaderStage stage = ShaderStage::Fragment;
  /// The innermost open branch or loop when the value was created, as the index of the node that
  /// opens it; NO_SCOPE outside every block. A value is readable only while that block is open.
  uint32_t scope = NO_SCOPE;
  /// The facts the builder records as it appends nodes; see IRValueFlag.
  uint8_t flags = 0;
  /// How many times the text spells the value. An operand that reaches the text through the
  /// variable its region lowers to is not a spelling.
  uint32_t uses = 0;
};

/// The facts a value carries, all recorded by the builder.
enum IRValueFlag : uint8_t {
  /// The value is a variable a region writes or reads one, so the text variable behind it may be
  /// written again before a later use.
  RegionDependent = 1,
  /// A varying some node reads.
  VaryingRead = 2,
  /// A varying some StoreVarying node writes.
  VaryingStored = 4,
};

/// Every kind of node. A value is the result of one node; a node whose kind spells an effect or a
/// control marker produces no value.
enum class IRNodeKind : uint8_t {
  // Pure: the result depends only on the operands and the node may print in place.
  ConstFloat,
  ConstInt,
  /// A boolean literal.
  ConstBool,
  Swizzle,
  Construct,
  Binary,
  /// A comparison of two values of one type, whose result is a bool of the operands' width.
  Compare,
  /// A boolean connective: the negation of one value, or the and / or of two.
  Logical,
  Convert,
  Call,
  Sample,
  /// A texture read with an explicit level: textureLod.
  SampleLod,
  /// A read of one texel: texelFetch.
  ImageFetch,
  /// The size of a texture: textureSize. The result is an int2.
  TextureSize,
  /// A texture read with an explicit gradient: textureGrad. It works in any control flow, since it
  /// takes the derivatives from its operands rather than reading them from neighbouring invocations.
  SampleGrad,
  Builtin,
  Index,
  /// One math form applied to its operands.
  Math,
  /// A screen-space derivative of a float value, which only the fragment stage computes.
  Derivative,
  /// The framebuffer color the fragment stage fetches. It reads nothing from the program, so it
  /// carries no operand, and its result is the value every later read spells.
  ReadDestinationColor,
  // Region values: defined by the node that opens the region they belong to.
  LoopCounter,
  LoopArg,
  IfMerge,
  LoopResult,
  // Effects.
  StoreColorOutput,
  StorePosition,
  StoreVarying,
  Discard,
  DiscardWhen,
  BreakWhen,
  // Control markers.
  IfBegin,
  IfEnd,
  ForBegin,
  ForEnd,
};

/// Whether the kind produces a value.
inline bool IsValueNode(IRNodeKind kind) {
  switch (kind) {
    case IRNodeKind::StoreColorOutput:
    case IRNodeKind::StorePosition:
    case IRNodeKind::StoreVarying:
    case IRNodeKind::Discard:
    case IRNodeKind::DiscardWhen:
    case IRNodeKind::BreakWhen:
    case IRNodeKind::IfBegin:
    case IRNodeKind::IfEnd:
    case IRNodeKind::ForBegin:
    case IRNodeKind::ForEnd:
      return false;
    default:
      return true;
  }
}

/// One node of a stage's list. Every operand of every kind lives in the stage's operand pool, so a
/// consumer reads them through one accessor and a new kind adds no field here.
struct IRNode {
  IRNodeKind kind = IRNodeKind::ConstFloat;
  /// The result type; Void for the kinds that produce no value.
  SLType type = SLType::Void;
  uint32_t operandOffset = 0;
  uint8_t operandCount = 0;
  /// The kind's own fact: the bits of a constant, the binary operator, the comparison, the
  /// connective, the math operation, the
  /// builtin, the operator id of a call, the sampler type of a read, the test a conditional makes,
  /// the packed mask of a component selection, or the index of the loop argument a region value
  /// belongs to.
  uint32_t aux = 0;
  /// Region values: the text variable the value lowers to. A loop argument and its result share
  /// one, so a slot reads as one variable before the loop, inside it and after it. A node that
  /// opens a branch or a loop: the index of the node that closes it, which the builder writes when
  /// the region closes.
  union {
    uint32_t temp = 0;
    uint32_t link;
  };
};

/// One stage's node list and the operand pool its nodes read from.
struct StageIR {
  std::vector<IRNode> nodes = {};
  std::vector<ValueID> operandPool = {};
  /// The value each node defines, indexed by node; INVALID_VALUE_ID for a node without a result.
  std::vector<ValueID> results = {};
  /// The nodes of the call and texture read kinds, in order: the assembler walks these lists
  /// instead of the stage.
  std::vector<uint32_t> calls = {};
  std::vector<uint32_t> samples = {};
  /// Whether a node of the kind is present.
  bool hasStorePosition = false;
  bool readsDestinationColor = false;
};

/// The operands of one node: a borrowed view into the stage's operand pool, never a copy.
class NodeOperands {
 public:
  NodeOperands() = default;

  NodeOperands(const ValueID* data, size_t count) : data_(data), count_(count) {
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

inline NodeOperands OperandsOf(const StageIR& stage, const IRNode& node) {
  return {stage.operandPool.data() + node.operandOffset, node.operandCount};
}

/// Whether the kind's value belongs to a region: a loop counter or argument, a branch merge or a
/// loop result.
inline bool IsRegionValue(IRNodeKind kind) {
  switch (kind) {
    case IRNodeKind::LoopCounter:
    case IRNodeKind::LoopArg:
    case IRNodeKind::IfMerge:
    case IRNodeKind::LoopResult:
      return true;
    default:
      return false;
  }
}

inline bool IsConstantNode(IRNodeKind kind) {
  return kind == IRNodeKind::ConstFloat || kind == IRNodeKind::ConstInt;
}

/// Whether the text always declares the kind's value: a call or a texture read is evaluated once,
/// at its definition.
inline bool IsAlwaysDeclared(IRNodeKind kind) {
  return kind == IRNodeKind::Call || kind == IRNodeKind::Sample || kind == IRNodeKind::SampleLod ||
         kind == IRNodeKind::ImageFetch || kind == IRNodeKind::SampleGrad ||
         kind == IRNodeKind::TextureSize;
}

/// How many operands a conditional node's test reads: one for a greater-than-zero test, two for
/// every comparison.
inline size_t ConditionOperandCount(const IRNode& node) {
  return static_cast<IRConditionOp>(node.aux) == IRConditionOp::GreaterThanZero ? 1 : 2;
}

/// The operands a ForBegin carries before its loop arguments: the initial value, the bound and the
/// step.
inline constexpr size_t LOOP_HEADER_FIXED_OPERANDS = 3;

/// The loop arguments a ForBegin carries: its operands past the fixed three. A header that does
/// not carry the three bounds carries no argument.
inline size_t LoopArgumentCount(const IRNode& begin) {
  return begin.operandCount > LOOP_HEADER_FIXED_OPERANDS
             ? begin.operandCount - LOOP_HEADER_FIXED_OPERANDS
             : 0;
}

/// Whether the ForEnd's yield k is one the body changed: bit k of the node's own fact.
inline bool LoopYieldChanged(const IRNode& end, size_t k) {
  return ((end.aux >> k) & 1u) != 0;
}

struct AttributeIR {
  std::string name = {};
  SLType type = SLType::Void;
  Precision precision = Precision::Default;
  uint32_t location = 0;
  /// The value this declaration owns. Readers resolve a declaration by this id; the name is
  /// only the spelling the shader prints.
  ValueID value = INVALID_VALUE_ID;
};

struct VaryingIR {
  std::string name = {};
  SLType type = SLType::Void;
  Precision precision = Precision::Default;
  uint32_t location = 0;
  bool flat = false;
  /// The value both stages read and write. Whether a node stores or reads it is a fact of that
  /// value: a varying that is read without a store names an input the vertex stage never produces,
  /// which the validation rejects.
  /// see AttributeIR::value.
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
  /// The value this declaration owns; see AttributeIR::value.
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
  /// The value this declaration owns; see AttributeIR::value.
  ValueID value = INVALID_VALUE_ID;
};

struct InterfaceIR {
  std::vector<AttributeIR> attributes = {};
  std::vector<VaryingIR> varyings = {};
  std::vector<UniformIR> uniforms = {};
  std::vector<UniformBlockIR> uniformBlocks = {};
  std::vector<SamplerIR> samplers = {};
};

/// The backend-neutral program representation. Every value is defined once: by an interface
/// declaration or by one node of its stage's list, and nothing carries storage.
///
/// The one rule every consumer relies on: a node's operand is an interface value, or is defined by
/// a node that precedes it in the same stage's list. Region values are no exception: a loop
/// argument is defined by its ForBegin, and a merge or a loop result by the End node that closes
/// the region, so a use after the region satisfies the rule and a use inside it does not.
struct ProgramIR {
  InterfaceIR interface = {};
  /// Every value, interface declarations first, then node results in the order the nodes were
  /// created.
  std::vector<IRValue> values = {};
  /// The spelling hints, in value order: only the values that carry one. A printing aid only: no
  /// consumer resolves a value by it.
  std::vector<std::pair<ValueID, std::string>> debugNames = {};
  StageIR vertex = {};
  StageIR fragment = {};

  const StageIR& Stage(ShaderStage stage) const {
    return stage == ShaderStage::Vertex ? vertex : fragment;
  }

  /// The node that defines a value, or null when the value is an interface declaration or the id
  /// is out of range.
  const IRNode* NodeOf(ValueID value) const {
    if (value >= values.size() || values[value].kind != IRValueKind::Node ||
        values[value].node == INVALID_NODE) {
      return nullptr;
    }
    const auto& list = Stage(values[value].stage).nodes;
    return values[value].node < list.size() ? &list[values[value].node] : nullptr;
  }

  const std::string* DebugNameOf(ValueID value) const {
    // The hints are appended in value order, so one binary search finds them.
    const auto found =
        std::lower_bound(debugNames.begin(), debugNames.end(), value,
                         [](const auto& entry, ValueID id) { return entry.first < id; });
    return found != debugNames.end() && found->first == value ? &found->second : nullptr;
  }

 private:
  friend class ProgramIRBuilder;
  ProgramIR() = default;
  ProgramIR(const ProgramIR&) = delete;
  ProgramIR& operator=(const ProgramIR&) = delete;
};

/// Returns the IEEE-754 binary32 bits of a float, without a double round-trip.
uint32_t FloatBits(float value);

}  // namespace tgfx
