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

#include <array>
#include <string>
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
struct Int1 {};     // bakes into a shader constant at the call site, so its C++ slot is an int
struct IntSlot {};  // a runtime int value (a uniform or a computed value), passed typed
struct Texture2D {};
struct Texture2DRect {};  // SLType::Texture2DRectSampler
struct TextureExternal {};  // SLType::TextureExternalSampler

// The single place a tag maps to its SLType.
template <typename Tag>
struct TagTraits;
template <>
struct TagTraits<Float1> {
  static constexpr SLType kType = SLType::Float;
};
template <>
struct TagTraits<Float2> {
  static constexpr SLType kType = SLType::Float2;
};
template <>
struct TagTraits<Float3> {
  static constexpr SLType kType = SLType::Float3;
};
template <>
struct TagTraits<Float4> {
  static constexpr SLType kType = SLType::Float4;
};
template <>
struct TagTraits<Float3x3> {
  static constexpr SLType kType = SLType::Float3x3;
};
template <>
struct TagTraits<Float4x4> {
  static constexpr SLType kType = SLType::Float4x4;
};
template <>
struct TagTraits<Int1> {
  static constexpr SLType kType = SLType::Int;
};
template <>
struct TagTraits<IntSlot> {
  static constexpr SLType kType = SLType::Int;
};
template <>
struct TagTraits<Texture2D> {
  static constexpr SLType kType = SLType::Texture2DSampler;
};
template <>
struct TagTraits<Texture2DRect> {
  static constexpr SLType kType = SLType::Texture2DRectSampler;
};
template <>
struct TagTraits<TextureExternal> {
  static constexpr SLType kType = SLType::TextureExternalSampler;
};

// The C++ parameter type the mirror's Emit takes for a tag: Int1 bakes into a constant, so
// its parameter is a plain int; every other tag passes a typed value.
template <typename Tag>
class Value;
template <typename Tag>
struct CppArgType {
  using Type = Value<Tag>;
};
template <>
struct CppArgType<Int1> {
  using Type = int;
};

// A typed handle to an IR value. Construction checks the IR value's SLType against the tag;
// CreateCall's own type check remains the backstop for anything the C++ layer cannot see.
// No conversion exists between Value<A> and Value<B>.
template <typename Tag>
class Value {
 public:
  Value() = default;

  ValueID id() const {
    return id_;
  }

  // The builder the value was created with; the expression operators below create their nodes
  // through it. A handle copied from another program is the caller's error to avoid.
  ProgramIRBuilder* builder() const {
    return builder_;
  }

  // Wraps an existing IR value; a type mismatch marks the program failed and returns the
  // invalid handle.
  static Value Make(ProgramIRBuilder* ir, ValueID id) {
    if (ir == nullptr || id == INVALID_VALUE_ID || id >= ir->IR().values.size() ||
        ir->IR().values[id].type != TagTraits<Tag>::kType) {
      if (ir != nullptr) {
        ir->MarkFailed("a typed value does not match its tag's SLType");
      }
      return Value();
    }
    return Value(ir, id);
  }

  // Only for a value whose tag a runtime branch decided (the rect/2D sampler split) or whose
  // invalid form is meaningful at the boundary. Everywhere else use Make, which checks the
  // IR value's SLType against the tag.
  static Value Unchecked(ProgramIRBuilder* ir, ValueID id) {
    return Value(ir, id);
  }

 private:
  Value(ProgramIRBuilder* ir, ValueID id) : builder_(ir), id_(id) {
  }
  ProgramIRBuilder* builder_ = nullptr;
  ValueID id_ = INVALID_VALUE_ID;
};

template <typename Tag>
inline void ProgramIRBuilder::StoreOutput(ValueID dst, const Value<Tag>& src) {
  StoreOutput(dst, src.id());
}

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

#define TGFX_VALUE_BINARY_OP(symbol, irOp)                                                     \
  template <typename A, typename B>                                                            \
  inline Value<typename BinaryTag<A, B>::Type> operator symbol(const Value<A>& left,           \
                                                               const Value<B>& right) {        \
    using Result = typename BinaryTag<A, B>::Type;                                             \
    auto* ir = left.builder() != nullptr ? left.builder() : right.builder();                   \
    if (ir == nullptr || left.id() == INVALID_VALUE_ID || right.id() == INVALID_VALUE_ID) {    \
      if (ir != nullptr) {                                                                     \
        ir->MarkFailed("an arithmetic operand has no IR value");                               \
      }                                                                                        \
      return Value<Result>();                                                                  \
    }                                                                                          \
    return Value<Result>::Make(ir, ir->CreateBinary(IRBinaryOp::irOp, left.id(), right.id())); \
  }

TGFX_VALUE_BINARY_OP(+, Add)
TGFX_VALUE_BINARY_OP(-, Sub)
TGFX_VALUE_BINARY_OP(*, Mul)
TGFX_VALUE_BINARY_OP(/, Div)

#undef TGFX_VALUE_BINARY_OP

/// A component selection of the given tag: Swizzle<Float2>(value, "xy").
template <typename Tag, typename Source>
inline Value<Tag> Swizzle(const Value<Source>& source, const std::string& mask) {
  return Value<Tag>::Make(source.builder(), source.builder()->CreateSwizzle(source.id(), mask));
}

/// A scalar constant as a typed handle.
inline Value<Float1> Float(ProgramIRBuilder* ir, float value) {
  return Value<Float1>::Make(ir, ir->CreateConstant(value));
}

/// A shared local: the declaration names it, assign() writes it, value() reads it. The handle
/// keeps the builder and the type, so an assignment of another type does not compile.
template <typename Tag>
class Local {
 public:
  Local(ProgramIRBuilder* ir, const char* name)
      : ir_(ir), value_(Value<Tag>::Make(ir, ir->CreateValue(TagTraits<Tag>::kType, Precision::High,
                                                             IRValueKind::Local, name))) {
  }

  Local(ProgramIRBuilder* ir, const char* name, const Value<Tag>& initial) : Local(ir, name) {
    assign(initial);
  }

  void assign(const Value<Tag>& value) {
    ir_->Assign({value_.id(), ""}, value.id());
  }

  Value<Tag> value() const {
    return value_;
  }

 private:
  ProgramIRBuilder* ir_;
  Value<Tag> value_;
};

/// Wraps a fixed array of IR values with one tag: the call sites of the long operators (the blur
/// kernel slots) read k[i] instead of repeating Value<T>::Make per argument.
template <typename Tag, size_t N>
inline std::array<Value<Tag>, N> TypedValues(ProgramIRBuilder* ir, const ValueID (&slots)[N]) {
  std::array<Value<Tag>, N> values = {};
  for (size_t i = 0; i < N; ++i) {
    values[i] = Value<Tag>::Make(ir, slots[i]);
  }
  return values;
}

// One parameter of an operator declaration: the C++ side of one .inc signature line.
struct OpParam {
  const char* name = "";
  SLType type = SLType::Void;
};

// The body side of one parameter: a typed value passes its id; an int bakes into a constant.
// The overloads keep the generated body uniform.
template <typename Tag>
inline ValueID EmitArg(ProgramIRBuilder* ir, const Value<Tag>& value) {
  (void)ir;
  return value.id();
}
inline ValueID EmitArg(ProgramIRBuilder* ir, int value) {
  return ir->CreateIntConstant(value);
}

// The four X-macro expansions every operator declaration uses. They only deduplicate spellings;
// the parameter list is the single source of the name constants, the mirror table, the typed
// Emit signature and the Emit body. A declaration lists its parameters with TGFX_<OP>_INPUTS(X).
#define TGFX_OP_PARAM(Tag, Name) , CppArgType<Tag>::Type Name
#define TGFX_OP_ARG(Tag, Name) EmitArg(ir, Name),
#define TGFX_OP_NAME(Tag, Name) static constexpr char Name[] = #Name;
#define TGFX_OP_ENTRY(Tag, Name) {Name, TagTraits<Tag>::kType},

// The whole operator declaration, derived from one parameter list. List is the name of the
// operator's X-macro list. The comma placement is deliberate: parameters are comma-prefixed
// (seeded by ir, so the signature has no trailing comma); arguments are comma-suffixed (a
// trailing comma is legal in a braced initializer list). The class name is the //@op name
// plus Op; the generator skips the glue class for listed operators, so a class here and a
// generated class can never coexist for one name.
#define TGFX_OP_DEFINE(List, Return, OpId, Symbol, Source)                                 \
  static constexpr char kOpName[] = #OpId;                                                 \
  static constexpr char kSymbol[] = Symbol;                                                \
  static constexpr char kSource[] = Source;                                                \
  List(TGFX_OP_NAME) static constexpr OpParam kParams[] = {List(TGFX_OP_ENTRY)};           \
  static constexpr uint32_t kParamCount = sizeof(kParams) / sizeof(kParams[0]);            \
  static Value<Return> Emit(ProgramIRBuilder* ir List(TGFX_OP_PARAM)) {                    \
    return Value<Return>::Make(ir, ir->CreateCall(OperatorID::OpId, {List(TGFX_OP_ARG)})); \
  }

}  // namespace tgfx
