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
#include <type_traits>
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
    return Select<Float1, SwizzleMask::X>();
  }
  Value<Float1> y() const {
    return Select<Float1, SwizzleMask::Y>();
  }
  Value<Float1> z() const {
    return Select<Float1, SwizzleMask::Z>();
  }
  Value<Float1> w() const {
    return Select<Float1, SwizzleMask::W>();
  }
  /// The alpha component. Alpha is component 3, which is the mask w() already carries: the node
  /// and its printed spelling are the ones a read of that channel always had.
  Value<Float1> a() const {
    return Select<Float1, SwizzleMask::W>();
  }
  Value<Float2> xy() const {
    return Select<Float2, SwizzleMask::XY>();
  }
  Value<Float2> zw() const {
    return Select<Float2, SwizzleMask::ZW>();
  }
  Value<Float3> xyz() const {
    return Select<Float3, SwizzleMask::XYZ>();
  }
  /// The three color components, the shape a premultiplied color splits into.
  Value<Float3> rgb() const {
    return Select<Float3, SwizzleMask::RGB>();
  }
  Value<Float4> xyzw() const {
    return Select<Float4, SwizzleMask::XYZW>();
  }
  Value<Float4> aaaa() const {
    return Select<Float4, SwizzleMask::AAAA>();
  }
  Value<Float4> rrrr() const {
    return Select<Float4, SwizzleMask::RRRR>();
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

  /// ValueAccess checks the owner before an expression consumes this handle.
  ProgramIRBuilder* builder() const {
    return builder_;
  }

  template <typename ResultTag, SwizzleMask (*MakeMask)()>
  Value<ResultTag> Select() const {
    constexpr auto mask = MakeMask();
    static_assert(SwizzleFits(mask, SLTypeComponentCount(TagTraits<Tag>::TYPE)),
                  "the selected component does not exist");
    static_assert(mask.count == SLTypeComponentCount(TagTraits<ResultTag>::TYPE));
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
  static ValueID Use(ProgramIRBuilder* ir, const Value<Tag>& value) {
    if (ir && value.valid() && value.builder() != ir) {
      ir->MarkFailed("a value belongs to another program");
      return INVALID_VALUE_ID;
    }
    return value.id();
  }

  template <typename A, typename B>
  static ProgramIRBuilder* Owner(const Value<A>& left, const Value<B>& right) {
    auto* ir = left.valid() ? left.builder() : right.builder();
    if (ir && (!left.valid() || !right.valid())) {
      ir->MarkFailed("a binary operand has no IR value");
      return nullptr;
    }
    return ir;
  }

  template <typename Tag>
  static ProgramIRBuilder* Ctx(const Value<Tag>& value) {
    return value.builder();
  }
};

template <IRBinaryOp Op, typename A, typename B>
using BinaryTag = std::enable_if_t<
    BinaryResult(Op, TagTraits<A>::TYPE, TagTraits<B>::TYPE) != SLType::Void,
    std::conditional_t<
        BinaryResult(Op, TagTraits<A>::TYPE, TagTraits<B>::TYPE) == TagTraits<A>::TYPE, A, B>>;

#define TGFX_VALUE_BINARY_OP(name, op)                                                          \
  template <typename A, typename B>                                                             \
  inline Value<BinaryTag<IRBinaryOp::op, A, B>> name(const Value<A>& left,                      \
                                                     const Value<B>& right) {                   \
    using Result = BinaryTag<IRBinaryOp::op, A, B>;                                             \
    auto* ir = ValueAccess::Owner(left, right);                                                 \
    if (!ir) {                                                                                  \
      return {};                                                                                \
    }                                                                                           \
    return Value<Result>::Make(ir, ir->CreateBinary(IRBinaryOp::op, ValueAccess::Use(ir, left), \
                                                    ValueAccess::Use(ir, right)));              \
  }
TGFX_VALUE_BINARY_OP(operator+, Add)
TGFX_VALUE_BINARY_OP(operator-, Sub)
TGFX_VALUE_BINARY_OP(operator*, Mul)
TGFX_VALUE_BINARY_OP(operator/, Div)
TGFX_VALUE_BINARY_OP(Min, Min)
TGFX_VALUE_BINARY_OP(Max, Max)
#undef TGFX_VALUE_BINARY_OP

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
    static_assert(std::is_same_v<Tag, Float1> || std::is_same_v<Tag, Int1>,
                  "Branch comparisons require scalar operands");
    Cond condition = {};
    auto* ir = ValueAccess::Owner(left, right);
    if (!ir) {
      return {};
    }
    condition.ir_ = ir;
    condition.op_ = op;
    condition.left_ = ValueAccess::Use(ir, left);
    condition.right_ = ValueAccess::Use(ir, right);
    if (condition.right_ == INVALID_VALUE_ID) {
      return {};
    }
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
  if (ir == nullptr || ValueAccess::Use(ir, test) == INVALID_VALUE_ID) {
    if (ir != nullptr) {
      ir->MarkFailed("a greater-than-zero test has no IR value");
    }
    return {};
  }
  condition.ir_ = ir;
  condition.op_ = IRConditionOp::GreaterThanZero;
  condition.left_ = ValueAccess::Use(ir, test);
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
  return Value<Float1>::Make(ir, ir->CreateConvert(ValueAccess::Use(ir, value), SLType::Float));
}

}  // namespace tgfx
