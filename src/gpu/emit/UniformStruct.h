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

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include "gpu/UniformData.h"
#include "gpu/emit/OpValue.h"
#include "gpu/ir/ProgramIRBuilder.h"
#include "tgfx/core/Matrix.h"

namespace tgfx {

/// Declares a uniform of the fragment stage under the current processor's name suffix.
inline ValueID FragmentUniform(ProgramIRBuilder* ir, const std::string& name, SLType type,
                               uint32_t count = 1) {
  return ir->AddOpUniform(name, type, ShaderStage::Fragment, count);
}

/// Declares a fragment uniform of the tag's type and returns it typed. The declaration and
/// the operator call share one spelling of the type.
///
/// These live here rather than beside the operator templates: a processor header that spells its
/// uniform table would otherwise pull the whole generated operator table through those templates.
template <typename Tag>
inline Value<Tag> FragmentUniform(ProgramIRBuilder* ir, const std::string& name) {
  return Value<Tag>::Make(ir, ir->AddOpUniform(name, TagTraits<Tag>::kType, ShaderStage::Fragment));
}

/**
 * The plain C++ value one uniform carries, derived from the tag the DSL already uses. The tag is
 * the single spelling of a uniform's type: the field a processor fills and the handle the emitter
 * reads both come from it, so the declaration and the upload cannot disagree about a width. A
 * uniform whose upload type is spelled separately is exactly how a float reached an int uniform
 * without a diagnostic -- both are four bytes.
 *
 * Scalar and kComponents describe the same field for an array uniform, whose data is the components
 * of every element packed back to back: the array's bytes are exactly the uniform's size, so a flat
 * scalar array is both the natural shape and the one a kernel's packed output already has.
 */
template <typename Tag>
struct UniformField;
template <>
struct UniformField<Float1> {
  using Type = float;
  using Scalar = float;
  static constexpr size_t kComponents = 1;
};
template <>
struct UniformField<Float2> {
  using Type = std::array<float, 2>;
  using Scalar = float;
  static constexpr size_t kComponents = 2;
};
template <>
struct UniformField<Float3> {
  using Type = std::array<float, 3>;
  using Scalar = float;
  static constexpr size_t kComponents = 3;
};
template <>
struct UniformField<Float4> {
  using Type = std::array<float, 4>;
  using Scalar = float;
  static constexpr size_t kComponents = 4;
};
template <>
struct UniformField<Float3x3> {
  // The std140 padding a mat3 column needs lives in UniformData's Matrix overload; a raw twelve
  // floats would pass the byte-size check and land the second column three floats early.
  using Type = Matrix;
  using Scalar = float;
  static constexpr size_t kComponents = 9;
};
template <>
struct UniformField<Float4x4> {
  using Type = std::array<float, 16>;
  using Scalar = float;
  static constexpr size_t kComponents = 16;
};
template <>
struct UniformField<IntSlot> {
  using Type = int32_t;
  using Scalar = int32_t;
  static constexpr size_t kComponents = 1;
};

// ---- The uniform struct ---------------------------------------------------------------------
//
// One macro call declares a processor's uniform table: the plain fields the upload fills, the
// typed handles the emitter reads, and the two walks that connect them. Every uniform is spelled
// once -- (tag, field name) -- and the field name is the uniform name the IR registers, so a
// declaration and an upload can no longer name the same uniform in two places.
//
// Each element is a parenthesized pair, which keeps the comma inside the parentheses and out of
// the macro argument list. An array uniform is not an element here: the two processors that carry
// one spell their struct by hand, because their slots are also read through a loop.

// Preprocessor plumbing: one expansion per element. The count has to be resolved in a separate
// expansion, because '##' cannot paste a name onto a __VA_ARGS__ that still holds several
// arguments; the second level hands the already-counted list to PICK.
#define TGFX_UNIFORM_CAT_(a, b) a##b
#define TGFX_UNIFORM_CAT(a, b) TGFX_UNIFORM_CAT_(a, b)
#define TGFX_UNIFORM_NARG(...) \
  TGFX_UNIFORM_NARG_(__VA_ARGS__, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0)
#define TGFX_UNIFORM_NARG_(...) TGFX_UNIFORM_PICK(__VA_ARGS__)
#define TGFX_UNIFORM_PICK(_1, _2, _3, _4, _5, _6, _7, _8, _9, _10, _11, _12, _13, _14, _15, _16, \
                          N, ...)                                                                \
  N
#define TGFX_UNIFORM_EACH(m, ...) \
  TGFX_UNIFORM_CAT(TGFX_UNIFORM_EACH_, TGFX_UNIFORM_NARG(__VA_ARGS__))(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_1(m, x) m(x)
#define TGFX_UNIFORM_EACH_2(m, x, ...) m(x) TGFX_UNIFORM_EACH_1(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_3(m, x, ...) m(x) TGFX_UNIFORM_EACH_2(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_4(m, x, ...) m(x) TGFX_UNIFORM_EACH_3(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_5(m, x, ...) m(x) TGFX_UNIFORM_EACH_4(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_6(m, x, ...) m(x) TGFX_UNIFORM_EACH_5(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_7(m, x, ...) m(x) TGFX_UNIFORM_EACH_6(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_8(m, x, ...) m(x) TGFX_UNIFORM_EACH_7(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_9(m, x, ...) m(x) TGFX_UNIFORM_EACH_8(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_10(m, x, ...) m(x) TGFX_UNIFORM_EACH_9(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_11(m, x, ...) m(x) TGFX_UNIFORM_EACH_10(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_12(m, x, ...) m(x) TGFX_UNIFORM_EACH_11(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_13(m, x, ...) m(x) TGFX_UNIFORM_EACH_12(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_14(m, x, ...) m(x) TGFX_UNIFORM_EACH_13(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_15(m, x, ...) m(x) TGFX_UNIFORM_EACH_14(m, __VA_ARGS__)
#define TGFX_UNIFORM_EACH_16(m, x, ...) m(x) TGFX_UNIFORM_EACH_15(m, __VA_ARGS__)

// One element is (Tag, Field) for a single uniform or (Tag, Field, Count) for an array uniform. The
// tag and the name must come out of either shape, so their accessors absorb an optional third
// half; the count accessor is only used where the shape is known to carry one.
#define TGFX_UNIFORM_TAG(pair) TGFX_UNIFORM_TAG_ pair
#define TGFX_UNIFORM_TAG_(...) TGFX_UNIFORM_TAG_A(__VA_ARGS__, )
#define TGFX_UNIFORM_TAG_A(tag, field, ...) tag
#define TGFX_UNIFORM_NAME(pair) TGFX_UNIFORM_NAME_ pair
#define TGFX_UNIFORM_NAME_(...) TGFX_UNIFORM_NAME_A(__VA_ARGS__, )
#define TGFX_UNIFORM_NAME_A(tag, field, ...) field
#define TGFX_UNIFORM_COUNT(pair) TGFX_UNIFORM_COUNT_ pair
#define TGFX_UNIFORM_COUNT_(tag, field, count) count

// The '#' operator only accepts a macro's own parameter, so the name reaches it through a second
// expansion that turns the field token into a string literal.
#define TGFX_UNIFORM_STRINGIZE_(token) #token
#define TGFX_UNIFORM_STRINGIZE(token) TGFX_UNIFORM_STRINGIZE_(token)

// The shape of an element picks its expansion: two halves declare one uniform, three declare an
// array. The upload is the same for both, because an array field's bytes are exactly the uniform's
// size -- only the field types and the declaration differ.
#define TGFX_UNIFORM_PICK_FIELD(base, pair) TGFX_UNIFORM_CAT(base, TGFX_UNIFORM_NARG pair)(pair)

#define TGFX_UNIFORM_HANDLE_FIELD(pair) TGFX_UNIFORM_PICK_FIELD(TGFX_UNIFORM_HANDLE_FIELD_, pair)
#define TGFX_UNIFORM_HANDLE_FIELD_2(pair) \
  ::tgfx::Value<TGFX_UNIFORM_TAG(pair)> TGFX_UNIFORM_NAME(pair);
#define TGFX_UNIFORM_HANDLE_FIELD_3(pair)                                                        \
  std::array<::tgfx::Value<TGFX_UNIFORM_TAG(pair)>, TGFX_UNIFORM_COUNT(pair)> TGFX_UNIFORM_NAME( \
      pair) = {};

#define TGFX_UNIFORM_DATA_FIELD(pair) TGFX_UNIFORM_PICK_FIELD(TGFX_UNIFORM_DATA_FIELD_, pair)
#define TGFX_UNIFORM_DATA_FIELD_2(pair) \
  ::tgfx::UniformField<TGFX_UNIFORM_TAG(pair)>::Type TGFX_UNIFORM_NAME(pair) = {};
// An array's data is the components of every element packed back to back, which is exactly the
// uniform's size and the shape a kernel's packed output already has.
#define TGFX_UNIFORM_DATA_FIELD_3(pair)                                                            \
  std::array<typename ::tgfx::UniformField<TGFX_UNIFORM_TAG(pair)>::Scalar,                        \
             ::tgfx::UniformField<TGFX_UNIFORM_TAG(pair)>::kComponents * TGFX_UNIFORM_COUNT(pair)> \
      TGFX_UNIFORM_NAME(pair) = {};

#define TGFX_UNIFORM_DECLARE(pair) TGFX_UNIFORM_PICK_FIELD(TGFX_UNIFORM_DECLARE_, pair)
#define TGFX_UNIFORM_DECLARE_2(pair)                                                 \
  handles.TGFX_UNIFORM_NAME(pair) = ::tgfx::FragmentUniform<TGFX_UNIFORM_TAG(pair)>( \
      ir, TGFX_UNIFORM_STRINGIZE(TGFX_UNIFORM_NAME(pair)));
// An array uniform is declared once and read one element at a time with a compile-time index: the
// operators take a scalar per parameter, and a dynamic index into a std140 block array is what the
// backends miscompile. Each handle is therefore an Index() of the declared array.
#define TGFX_UNIFORM_DECLARE_3(pair)                                                            \
  {                                                                                             \
    const auto array_ =                                                                         \
        ::tgfx::FragmentUniform(ir, TGFX_UNIFORM_STRINGIZE(TGFX_UNIFORM_NAME(pair)),            \
                                ::tgfx::TagTraits<TGFX_UNIFORM_TAG(pair)>::kType,               \
                                static_cast<uint32_t>(TGFX_UNIFORM_COUNT(pair)));               \
    for (size_t index_ = 0; index_ < static_cast<size_t>(TGFX_UNIFORM_COUNT(pair)); ++index_) { \
      handles.TGFX_UNIFORM_NAME(pair)[index_] = ::tgfx::Value<TGFX_UNIFORM_TAG(pair)>::Make(    \
          ir, ir->Index(array_, ir->CreateIntConstant(static_cast<int32_t>(index_))));          \
    }                                                                                           \
  }

#define TGFX_UNIFORM_UPLOAD(pair) \
  data->setData(TGFX_UNIFORM_STRINGIZE(TGFX_UNIFORM_NAME(pair)), TGFX_UNIFORM_NAME(pair));

/**
 * The vertex-stage sibling of TGFX_UNIFORM_STRUCT: the same table, declared in the vertex stage. A
 * geometry processor carries uniforms in both stages -- its transform matrix in the vertex block and
 * its colour in the fragment block -- so it declares one table per stage and uploads each into the
 * matching UniformData.
 */
#define TGFX_VERTEX_UNIFORM_STRUCT(StructName, ...)             \
  struct StructName {                                           \
    struct Handles {                                            \
      TGFX_UNIFORM_EACH(TGFX_UNIFORM_HANDLE_FIELD, __VA_ARGS__) \
    };                                                          \
    TGFX_UNIFORM_EACH(TGFX_UNIFORM_DATA_FIELD, __VA_ARGS__)     \
    static Handles declare(::tgfx::ProgramIRBuilder* ir) {      \
      Handles handles = {};                                     \
      TGFX_UNIFORM_EACH(TGFX_VERTEX_DECLARE, __VA_ARGS__)       \
      return handles;                                           \
    }                                                           \
    void upload(::tgfx::UniformData* data) const {              \
      TGFX_UNIFORM_EACH(TGFX_UNIFORM_UPLOAD, __VA_ARGS__)       \
    }                                                           \
  };

#define TGFX_VERTEX_DECLARE(pair)                                                \
  handles.TGFX_UNIFORM_NAME(pair) = ::tgfx::Value<TGFX_UNIFORM_TAG(pair)>::Make( \
      ir, ir->AddOpUniform(TGFX_UNIFORM_STRINGIZE(TGFX_UNIFORM_NAME(pair)),      \
                           ::tgfx::TagTraits<TGFX_UNIFORM_TAG(pair)>::kType,     \
                           ::tgfx::ShaderStage::Vertex));

/**
 * Declares a processor's uniform table. Every element is (tag, field name) for one uniform or
 * (tag, field name, count) for an array uniform; the field name is the uniform name the IR
 * registers and the element order is the std140 block layout.
 *
 *   TGFX_UNIFORM_STRUCT(FParameters,
 *     (Float4, rect)
 *     (Float1, antiAlias)
 *     (Float4, kernelSlot, 17))
 *
 * expands to a struct with one plain field per element, a Handles struct with one typed handle per
 * element (an array uniform gets one handle per element, each an Index() of the declared array),
 * declare() which registers them in order, and upload() which writes every field by name. A
 * processor fills the fields in onSetData and calls upload(); it names no uniform twice and spells
 * no type twice.
 */
#define TGFX_UNIFORM_STRUCT(StructName, ...)                                     \
  struct StructName {                                                            \
    struct Handles {                                                             \
      TGFX_UNIFORM_EACH(TGFX_UNIFORM_HANDLE_FIELD, __VA_ARGS__)                  \
    };                                                                           \
    TGFX_UNIFORM_EACH(TGFX_UNIFORM_DATA_FIELD, __VA_ARGS__)                      \
    /* Registers every field as a fragment uniform, in element order. */         \
    static Handles declare(::tgfx::ProgramIRBuilder* ir) {                       \
      Handles handles = {};                                                      \
      TGFX_UNIFORM_EACH(TGFX_UNIFORM_DECLARE, __VA_ARGS__)                       \
      return handles;                                                            \
    }                                                                            \
    /* Writes every field into the block under the name it was declared with. */ \
    void upload(::tgfx::UniformData* data) const {                               \
      TGFX_UNIFORM_EACH(TGFX_UNIFORM_UPLOAD, __VA_ARGS__)                        \
    }                                                                            \
  };

}  // namespace tgfx
