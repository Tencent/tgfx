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

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "gpu/SLType.h"
#include "gpu/ir/IRTypeRules.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

// Type tags: one empty struct per shader-language type the mirrored operators use. A tag is a
// distinct C++ type, so a value of one type cannot silently fill a parameter slot of another.
// Extend the set per migrated operator; do not add a tag that nothing uses yet.
struct Float1 {};
struct Float2 {};
struct Float3 {};
struct Float4 {};
struct Float3x3 {};
struct Float4x4 {};
struct Int1 {};
struct Texture2D {};
struct Texture2DRect {};    // SLType::Texture2DRectSampler
struct TextureExternal {};  // SLType::TextureExternalSampler

// The single place a tag maps to its SLType.
template <typename Tag>
struct TagTraits;
template <>
struct TagTraits<Float1> {
  static constexpr SLType TYPE = SLType::Float;
};
template <>
struct TagTraits<Float2> {
  static constexpr SLType TYPE = SLType::Float2;
};
template <>
struct TagTraits<Float3> {
  static constexpr SLType TYPE = SLType::Float3;
};
template <>
struct TagTraits<Float4> {
  static constexpr SLType TYPE = SLType::Float4;
};
template <>
struct TagTraits<Float3x3> {
  static constexpr SLType TYPE = SLType::Float3x3;
};
template <>
struct TagTraits<Float4x4> {
  static constexpr SLType TYPE = SLType::Float4x4;
};
template <>
struct TagTraits<Int1> {
  static constexpr SLType TYPE = SLType::Int;
};
template <>
struct TagTraits<Texture2D> {
  static constexpr SLType TYPE = SLType::Texture2DSampler;
};
template <>
struct TagTraits<Texture2DRect> {
  static constexpr SLType TYPE = SLType::Texture2DRectSampler;
};
template <>
struct TagTraits<TextureExternal> {
  static constexpr SLType TYPE = SLType::TextureExternalSampler;
};

template <typename Tag>
class Value;

// A typed handle to an IR value. Construction checks the IR value's SLType against the tag;
// CreateCall's own type check remains the backstop for anything the C++ layer cannot see.
// No conversion exists between Value<A> and Value<B>.
template <typename Tag>
class Value {
 public:
  Value() = default;

  /// Whether the handle names a value. An invalid handle propagates: every operator below returns
  /// another invalid handle, so a processor reads it once instead of guarding each step.
  bool valid() const {
    return id_ != INVALID_VALUE_ID;
  }

  // Wraps an existing IR value; a missing or mismatched value marks the program failed and
  // returns the invalid handle. Each cause names itself: a missing id is the symptom of an
  // earlier failure, and reporting it as a type mismatch hides the origin.
  static Value Make(ProgramIRBuilder* ir, ValueID id) {
    if (ir == nullptr) {
      return Value();
    }
    if (id == INVALID_VALUE_ID) {
      ir->MarkFailed("a typed value was created from a missing value");
      return Value();
    }
    if (id >= ir->IR().values.size()) {
      ir->MarkFailed("a typed value names an id outside the IR value table");
      return Value();
    }
    if (ir->IR().values[id].type != TagTraits<Tag>::TYPE) {
      ir->MarkFailed("a typed value does not match its tag's SLType");
      return Value();
    }
    return Value(ir, id);
  }

  /// A component selection whose mask is a compile-time constant, so the node carries an already
  /// parsed mask and the runtime only appends it.
  Value<Float1> x() const {
    return Select<Float1>(SwizzleMask::X());
  }
  Value<Float1> y() const {
    return Select<Float1>(SwizzleMask::Y());
  }
  Value<Float1> z() const {
    return Select<Float1>(SwizzleMask::Z());
  }
  Value<Float1> w() const {
    return Select<Float1>(SwizzleMask::W());
  }
  /// The alpha component. Alpha is component 3, which is the mask w() already carries: the node
  /// and its printed spelling are the ones a read of that channel always had.
  Value<Float1> a() const {
    return Select<Float1>(SwizzleMask::W());
  }
  Value<Float2> xy() const {
    return Select<Float2>(SwizzleMask::XY());
  }
  Value<Float2> zw() const {
    return Select<Float2>(SwizzleMask::ZW());
  }
  Value<Float3> xyz() const {
    return Select<Float3>(SwizzleMask::XYZ());
  }
  /// The three color components, the shape a premultiplied color splits into.
  Value<Float3> rgb() const {
    return Select<Float3>(SwizzleMask::RGB());
  }
  Value<Float4> xyzw() const {
    return Select<Float4>(SwizzleMask::XYZW());
  }
  Value<Float4> aaaa() const {
    return Select<Float4>(SwizzleMask::AAAA());
  }
  Value<Float4> rrrr() const {
    return Select<Float4>(SwizzleMask::RRRR());
  }

  /// The general form for a mask the named methods do not carry. Only the length is a compile-time
  /// fact (the array bound is a template parameter); the letters are checked when the builder
  /// parses the spelling, because a function parameter's value is not a constant expression. A
  /// mask the named methods already carry should use them: those need no string at all.
  template <typename ResultTag, size_t N>
  Value<ResultTag> Select(const char (&spelling)[N]) const {
    static_assert(N >= 2 && N <= 5, "a swizzle spelling selects one to four of x y z w r g b a");
    // The spelling carries its terminating NUL, so N - 1 is the component count. A mask narrower
    // or wider than the result tag is a type error, not a failure the builder reports at run time.
    static_assert(N - 1 == SLTypeComponentCount(TagTraits<ResultTag>::TYPE),
                  "the swizzle spelling and the result tag select a different component count");
    if (builder_ == nullptr) {
      return Value<ResultTag>();
    }
    return Value<ResultTag>::Make(builder_, builder_->CreateSwizzle(id_, std::string(spelling)));
  }

 private:
  friend struct ValueAccess;
  Value(ProgramIRBuilder* ir, ValueID id) : builder_(ir), id_(id) {
  }

  /// The value's id. Private because a processor reads a coordinate, not an id: the operators below
  /// and the generated operator glue reach it through ValueAccess, and nothing else may.
  ValueID id() const {
    return id_;
  }

  /// The builder the value was created with; the expression operators below create their nodes
  /// through it. Nothing validates the handle against this builder: a handle copied from another
  /// program is undefined, so only values returned by this builder's own operators are usable.
  ProgramIRBuilder* builder() const {
    return builder_;
  }

  template <typename ResultTag>
  Value<ResultTag> Select(const SwizzleMask& mask) const {
    // A handle that came from no program has no builder to create through. Every other value
    // method guards the same way, so an unowned handle yields an invalid handle instead of a
    // crash and the failure surfaces where a builder can report it.
    if (builder_ == nullptr) {
      return Value<ResultTag>();
    }
    return Value<ResultTag>::Make(builder_, builder_->CreateSwizzle(id_, mask));
  }

  ProgramIRBuilder* builder_ = nullptr;
  ValueID id_ = INVALID_VALUE_ID;
};

/// The one channel to a value's id and builder. The operators below and the generated operator
/// glue use it; a processor body never does, which is what keeps an id out of that layer.
struct ValueAccess {
  template <typename Tag>
  static ValueID Id(const Value<Tag>& value) {
    return value.id();
  }

  template <typename Tag>
  static ProgramIRBuilder* Ctx(const Value<Tag>& value) {
    return value.builder();
  }
};

// The result tag of an arithmetic operation. Only the listed pairs are legal: a vector with its
// own type or with the scalar, both orders. A missing specialization makes the mispaired
// expression a compile error instead of a silently widened result.
template <typename A, typename B>
struct BinaryTag;
template <>
struct BinaryTag<Float1, Float1> {
  using Type = Float1;
};
template <>
struct BinaryTag<Float2, Float2> {
  using Type = Float2;
};
template <>
struct BinaryTag<Float3, Float3> {
  using Type = Float3;
};
template <>
struct BinaryTag<Float4, Float4> {
  using Type = Float4;
};
template <>
struct BinaryTag<Float1, Float2> {
  using Type = Float2;
};
template <>
struct BinaryTag<Float2, Float1> {
  using Type = Float2;
};
template <>
struct BinaryTag<Float1, Float3> {
  using Type = Float3;
};
template <>
struct BinaryTag<Float3, Float1> {
  using Type = Float3;
};
template <>
struct BinaryTag<Float1, Float4> {
  using Type = Float4;
};
template <>
struct BinaryTag<Float4, Float1> {
  using Type = Float4;
};
// A matrix pairs with its own type (a sum, a difference or a product of two matrices) and with the
// vector of its dimension (a matrix times a vector, both orders). The type rules reject every other
// matrix pairing, so a missing specialization is the compile-time half of that rule.
template <>
struct BinaryTag<Float3x3, Float3x3> {
  using Type = Float3x3;
};
template <>
struct BinaryTag<Float4x4, Float4x4> {
  using Type = Float4x4;
};
template <>
struct BinaryTag<Float3x3, Float3> {
  using Type = Float3;
};
template <>
struct BinaryTag<Float3, Float3x3> {
  using Type = Float3;
};
template <>
struct BinaryTag<Float4x4, Float4> {
  using Type = Float4;
};
template <>
struct BinaryTag<Float4, Float4x4> {
  using Type = Float4;
};
// Integer arithmetic takes two int scalars, the only int shape the type rules accept.
template <>
struct BinaryTag<Int1, Int1> {
  using Type = Int1;
};

/// The result tag of a sum or a difference. Both sides must carry one shape: GLSL has no scalar
/// form for either, and the IR type rules reject a mixed pair. The table is the diagonal alone, so
/// a mixed pair fails to compile instead of failing when the IR is built.
template <typename A, typename B>
struct AddSubTag;
template <>
struct AddSubTag<Float1, Float1> {
  using Type = Float1;
};
template <>
struct AddSubTag<Float2, Float2> {
  using Type = Float2;
};
template <>
struct AddSubTag<Float3, Float3> {
  using Type = Float3;
};
template <>
struct AddSubTag<Float4, Float4> {
  using Type = Float4;
};
template <>
struct AddSubTag<Float3x3, Float3x3> {
  using Type = Float3x3;
};
template <>
struct AddSubTag<Float4x4, Float4x4> {
  using Type = Float4x4;
};
template <>
struct AddSubTag<Int1, Int1> {
  using Type = Int1;
};

/// The result tag of a min or max. The type rules take two operands of one type and never widen a
/// scalar, and they reject a matrix outright, so only the pairs below are legal.
template <typename A, typename B>
struct MinMaxTag;
template <>
struct MinMaxTag<Float1, Float1> {
  using Type = Float1;
};
template <>
struct MinMaxTag<Float2, Float2> {
  using Type = Float2;
};
template <>
struct MinMaxTag<Float3, Float3> {
  using Type = Float3;
};
template <>
struct MinMaxTag<Float4, Float4> {
  using Type = Float4;
};
template <>
struct MinMaxTag<Int1, Int1> {
  using Type = Int1;
};

// One operand pair may not straddle two programs: a handle copied from another builder names a
// value this builder's table does not carry. The operand that owns a builder decides, and a second
// builder is reported instead of being silently dropped.
#define TGFX_VALUE_OPERANDS(left, right, Result)                                    \
  auto* ir = ValueAccess::Ctx(left);                                                \
  if (ir == nullptr) {                                                              \
    ir = ValueAccess::Ctx(right);                                                   \
  } else if (ValueAccess::Ctx(right) != nullptr && ValueAccess::Ctx(right) != ir) { \
    ir->MarkFailed("an arithmetic operand belongs to another program");             \
    return Value<Result>();                                                         \
  }                                                                                 \
  if (ir == nullptr || ValueAccess::Id(left) == INVALID_VALUE_ID ||                 \
      ValueAccess::Id(right) == INVALID_VALUE_ID) {                                 \
    if (ir != nullptr) {                                                            \
      ir->MarkFailed("an arithmetic operand has no IR value");                      \
    }                                                                               \
    return Value<Result>();                                                         \
  }

#define TGFX_VALUE_BINARY_OP(symbol, irOp, TagTable)                                            \
  template <typename A, typename B>                                                             \
  inline Value<typename TagTable<A, B>::Type> operator symbol(const Value<A>& left,             \
                                                              const Value<B>& right) {          \
    using Result = typename TagTable<A, B>::Type;                                               \
    TGFX_VALUE_OPERANDS(left, right, Result)                                                    \
    return Value<Result>::Make(                                                                 \
        ir, ir->CreateBinary(IRBinaryOp::irOp, ValueAccess::Id(left), ValueAccess::Id(right))); \
  }

// A sum or a difference keeps both sides in one shape; a product or a quotient may widen a scalar
// to the other side, so the two pairs own separate tables.
TGFX_VALUE_BINARY_OP(+, Add, AddSubTag)
TGFX_VALUE_BINARY_OP(-, Sub, AddSubTag)
TGFX_VALUE_BINARY_OP(*, Mul, BinaryTag)
TGFX_VALUE_BINARY_OP(/, Div, BinaryTag)

#undef TGFX_VALUE_BINARY_OP

#define TGFX_VALUE_MINMAX(name, irOp)                                                              \
  template <typename A, typename B>                                                                \
  inline Value<typename MinMaxTag<A, B>::Type> name(const Value<A>& left, const Value<B>& right) { \
    using Result = typename MinMaxTag<A, B>::Type;                                                 \
    TGFX_VALUE_OPERANDS(left, right, Result)                                                       \
    return Value<Result>::Make(                                                                    \
        ir, ir->CreateBinary(IRBinaryOp::irOp, ValueAccess::Id(left), ValueAccess::Id(right)));    \
  }

TGFX_VALUE_MINMAX(Min, Min)
TGFX_VALUE_MINMAX(Max, Max)

/// One math form over its operands. The result has the shape the caller names, which is the first
/// operand's: a pow or an atan2 takes two of one shape, a smoothstep or a mix takes a scalar edge
/// or weight beside it.
template <typename Result, typename A, typename B>
inline Value<Result> Math(IRMathOp op, const Value<A>& first, const Value<B>& second) {
  auto* ir = ValueAccess::Ctx(first);
  const auto left = ValueAccess::Id(first);
  const auto right = ValueAccess::Id(second);
  if (ir == nullptr || left == INVALID_VALUE_ID || right == INVALID_VALUE_ID) {
    if (ir != nullptr) {
      ir->MarkFailed("a math operand has no IR value");
    }
    return Value<Result>();
  }
  return Value<Result>::Make(ir, ir->CreateMath(op, {left, right}));
}

template <typename Result, typename A, typename B, typename C>
inline Value<Result> Math(IRMathOp op, const Value<A>& first, const Value<B>& second,
                          const Value<C>& third) {
  auto* ir = ValueAccess::Ctx(first);
  const auto ids = {ValueAccess::Id(first), ValueAccess::Id(second), ValueAccess::Id(third)};
  if (ir == nullptr) {
    return Value<Result>();
  }
  std::vector<ValueID> args = {};
  for (const auto id : ids) {
    if (id == INVALID_VALUE_ID) {
      ir->MarkFailed("a math operand has no IR value");
      return Value<Result>();
    }
    args.push_back(id);
  }
  return Value<Result>::Make(ir, ir->CreateMath(op, args));
}

#undef TGFX_VALUE_MINMAX
#undef TGFX_VALUE_OPERANDS

class Cond;

template <typename Tag>
Cond Equal(const Value<Tag>& left, const Value<Tag>& right);
template <typename Tag>
Cond NotEqual(const Value<Tag>& left, const Value<Tag>& right);
template <typename Tag>
Cond LessEqual(const Value<Tag>& left, const Value<Tag>& right);
Cond GreaterThanZero(const Value<Float1>& test);

/// The test a conditional statement makes. The IR has no boolean value, so a comparison exists
/// only as the operands a statement reads: a Cond carries them from the factory that spells the
/// comparison to the statement that consumes it, and no other call can take one.
class Cond {
 public:
  Cond() = default;

  /// Whether the condition names the operands its comparison reads.
  bool valid() const {
    return ir_ != nullptr && left_ != INVALID_VALUE_ID;
  }

 private:
  friend class ShaderCtx;
  template <typename Tag>
  friend Cond Equal(const Value<Tag>& left, const Value<Tag>& right);
  template <typename Tag>
  friend Cond NotEqual(const Value<Tag>& left, const Value<Tag>& right);
  template <typename Tag>
  friend Cond LessEqual(const Value<Tag>& left, const Value<Tag>& right);
  friend Cond GreaterThanZero(const Value<Float1>& test);

  /// Packs two operands of one program into a condition. A pair that straddles two programs or
  /// names a missing value reports through the builder and yields no condition.
  template <typename Tag>
  static Cond Make(IRConditionOp op, const Value<Tag>& left, const Value<Tag>& right) {
    Cond condition = {};
    auto* ir = ValueAccess::Ctx(left);
    if (ir == nullptr) {
      ir = ValueAccess::Ctx(right);
    } else if (ValueAccess::Ctx(right) != nullptr && ValueAccess::Ctx(right) != ir) {
      ir->MarkFailed("a comparison operand belongs to another program");
      return {};
    }
    if (ir == nullptr || ValueAccess::Id(left) == INVALID_VALUE_ID ||
        ValueAccess::Id(right) == INVALID_VALUE_ID) {
      if (ir != nullptr) {
        ir->MarkFailed("a comparison operand has no IR value");
      }
      return {};
    }
    condition.ir_ = ir;
    condition.op_ = op;
    condition.left_ = ValueAccess::Id(left);
    condition.right_ = ValueAccess::Id(right);
    return condition;
  }

  ProgramIRBuilder* ir_ = nullptr;
  IRConditionOp op_ = IRConditionOp::GreaterThanZero;
  ValueID left_ = INVALID_VALUE_ID;
  ValueID right_ = INVALID_VALUE_ID;
};

template <typename Tag>
inline Cond Equal(const Value<Tag>& left, const Value<Tag>& right) {
  return Cond::Make(IRConditionOp::Equal, left, right);
}

template <typename Tag>
inline Cond NotEqual(const Value<Tag>& left, const Value<Tag>& right) {
  return Cond::Make(IRConditionOp::NotEqual, left, right);
}

template <typename Tag>
inline Cond LessEqual(const Value<Tag>& left, const Value<Tag>& right) {
  return Cond::Make(IRConditionOp::LessEqual, left, right);
}

inline Cond GreaterThanZero(const Value<Float1>& test) {
  Cond condition = {};
  auto* ir = ValueAccess::Ctx(test);
  if (ir == nullptr || ValueAccess::Id(test) == INVALID_VALUE_ID) {
    if (ir != nullptr) {
      ir->MarkFailed("a greater-than-zero test has no IR value");
    }
    return {};
  }
  condition.ir_ = ir;
  condition.op_ = IRConditionOp::GreaterThanZero;
  condition.left_ = ValueAccess::Id(test);
  return condition;
}

/// A scalar constant as a typed handle. A null builder yields the invalid handle instead of
/// dereferencing it.
inline Value<Float1> Float(ProgramIRBuilder* ir, float value) {
  if (ir == nullptr) {
    return Value<Float1>();
  }
  return Value<Float1>::Make(ir, ir->CreateConstant(value));
}

/// An int constant as a typed handle. A null builder yields the invalid handle instead of
/// dereferencing it.
inline Value<Int1> Int(ProgramIRBuilder* ir, int32_t value) {
  if (ir == nullptr) {
    return Value<Int1>();
  }
  return Value<Int1>::Make(ir, ir->CreateIntConstant(value));
}

/// The float value an int value converts to. A null builder yields the invalid handle instead of
/// dereferencing it.
inline Value<Float1> ToFloat(ProgramIRBuilder* ir, Value<Int1> value) {
  if (ir == nullptr) {
    return Value<Float1>();
  }
  return Value<Float1>::Make(ir, ir->CreateConvert(ValueAccess::Id(value), SLType::Float));
}

/// A variable a processor writes and reads. The handle keeps the builder and the type, so an
/// assignment of another type does not compile. The variable itself is a slot in the builder: it
/// carries the current definition of every component, and the program it builds stays single
/// assignment. A null builder yields a handle whose every call does nothing.
template <typename Tag>
class Local {
 public:
  Local(ProgramIRBuilder* ir, const char* name)
      : ir_(ir), slot_(ir != nullptr ? ir->CreateSlot(TagTraits<Tag>::TYPE, name) : 0) {
  }

  Local(ProgramIRBuilder* ir, const char* name, const Value<Tag>& initial) : Local(ir, name) {
    assign(initial);
  }

  /// Defines the whole variable as the given value.
  /// @param value The value every component takes.
  void assign(const Value<Tag>& value) {
    if (ir_ == nullptr) {
      return;
    }
    ir_->AssignSlot(slot_, ValueAccess::Id(value));
  }

  /// Writes one component of the variable: the plane readers of a YUV texture accumulate into a
  /// shared variable channel by channel, and the destination's width is checked against the
  /// source's.
  /// @param component The component spelling the destination carries, such as "x" or "yz".
  /// @param value     The value the selected components take.
  void assignComponent(const char* component, const Value<Float1>& value) {
    assignComponents(component, ValueAccess::Id(value));
  }

  /// Writes two components of the variable at once: a subsampled chroma plane carries two channels
  /// that land in adjacent fields of the shared variable.
  /// @param component The component spelling the destination carries, such as "yz".
  /// @param value     The value the selected components take.
  void assignComponent(const char* component, const Value<Float2>& value) {
    assignComponents(component, ValueAccess::Id(value));
  }

  /// The variable's current definition. A slot has no storage of its own, so the handle and the
  /// reading are one value: a later write defines the variable again and leaves this one untouched.
  Value<Tag> read() const {
    if (ir_ == nullptr) {
      return Value<Tag>();
    }
    return Value<Tag>::Make(ir_, ir_->ReadSlot(slot_));
  }

  /// The same as read(): a slot names a definition, not storage, so there is no second spelling.
  Value<Tag> handle() const {
    return read();
  }

 private:
  void assignComponents(const char* component, ValueID value) {
    if (ir_ == nullptr) {
      return;
    }
    SwizzleMask mask = {};
    if (!ParseSwizzleMask(component, &mask)) {
      ir_->MarkFailed("an assignment names a component the local does not carry");
      return;
    }
    ir_->AssignSlotComponent(slot_, mask, value);
  }

  ProgramIRBuilder* ir_ = nullptr;
  ProgramIRBuilder::SlotID slot_ = 0;
};

}  // namespace tgfx
