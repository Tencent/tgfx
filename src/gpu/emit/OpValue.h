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

#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

// Type tags: one empty struct per shader-language type the mirrored operators use. A tag is a
// distinct C++ type, so a value of one type cannot silently fill a parameter slot of another.
// Extend the set per migrated operator; do not add a tag that nothing uses yet.
struct Float1 {};
struct Float2 {};
struct HighpFloat2 {};  // SLType::Float2 at Precision::High; distinct from Float2 on purpose
struct Float3 {};
struct Float4 {};
struct Float3x3 {};
struct Float4x4 {};
struct Int1 {};    // bakes into a shader constant at the call site, so its C++ slot is an int
struct IntSlot {};  // a runtime int value (a uniform or a computed value), passed typed
struct Texture2D {};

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
struct TagTraits<HighpFloat2> {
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

// The tag's precision, for the mirror table's third column.
template <typename Tag>
struct TagPrecision {
  static constexpr Precision value = Precision::Default;
};
template <>
struct TagPrecision<HighpFloat2> {
  static constexpr Precision value = Precision::High;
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
    return Value(id);
  }

  // For results whose type the IR itself just checked (CreateCall's return value).
  static Value Unchecked(ValueID id) {
    return Value(id);
  }

 private:
  explicit Value(ValueID id) : id_(id) {
  }
  ValueID id_ = INVALID_VALUE_ID;
};

// One parameter of an operator declaration: the C++ side of one .inc signature line.
struct OpParam {
  const char* name = "";
  SLType type = SLType::Void;
  Precision precision = Precision::Default;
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
// Emit signature and the Emit body. A declaration lists its parameters with TGXX_<OP>_INPUTS(X).
#define TGFX_OP_PARAM(Tag, Name) , CppArgType<Tag>::Type Name
#define TGFX_OP_ARG(Tag, Name) EmitArg(ir, Name),
#define TGFX_OP_NAME(Tag, Name) static constexpr char Name[] = #Name;
#define TGFX_OP_ENTRY(Tag, Name) {Name, TagTraits<Tag>::kType, TagPrecision<Tag>::value},

// The whole operator declaration, derived from one parameter list. List is the name of the
// operator's X-macro list. The comma placement is deliberate: parameters are comma-prefixed
// (seeded by ir, so the signature has no trailing comma); arguments are comma-suffixed (a
// trailing comma is legal in a braced initializer list). The class name is the //@op name
// plus Op; the generator skips the glue class for listed operators, so a class here and a
// generated class can never coexist for one name.
#define TGFX_OP_DEFINE(List, Return, OpId, Symbol, Source)                                  \
  static constexpr char kOpName[] = #OpId;                                                  \
  static constexpr char kSymbol[] = Symbol;                                                 \
  static constexpr char kSource[] = Source;                                                 \
  List(TGFX_OP_NAME) static constexpr OpParam kParams[] = {List(TGFX_OP_ENTRY)};            \
  static constexpr uint32_t kParamCount = sizeof(kParams) / sizeof(kParams[0]);             \
  static Value<Return> Emit(ProgramIRBuilder* ir List(TGFX_OP_PARAM)) {                     \
    return Value<Return>::Unchecked(ir->CreateCall(OperatorID::OpId, {List(TGFX_OP_ARG)})); \
  }

}  // namespace tgfx
