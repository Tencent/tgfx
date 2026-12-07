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

#include <optional>
#include <string>
#include <vector>
#include "gpu/SamplerHandle.h"
#include "gpu/SLType.h"
#include "gpu/emit/OpValue.h"
#include "gpu/ir/CoordValue.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

class ShaderVar;

/// One emission's typed surface. A processor that reads its inputs through the accessors below and
/// writes its outputs through out() / outColor() / outCoverage() names no value id, no type
/// spelling and no IR enum: every concept of the IR layer stays behind this class.
///
/// The three stage roles share one class because they share every input shape: a fragment processor
/// reads a coordinate, a geometry processor reads an attribute and an xfer processor reads a
/// destination color. A stage that has no such input reports through the builder from the accessor
/// that asked for it, so a processor needs no entry guard.
class ShaderCtx {
 public:
  ShaderCtx() = default;

  /// The builder every accessor creates its nodes through. The generated operator glue takes it as
  /// its first argument, so a processor still names it in that one position until the glue moves
  /// behind this class too.
  ProgramIRBuilder* ir = nullptr;

  // ── Declaration ────────────────────────────────────────────────────────────────────────────
  /// A local of the tag's type. The name is a printing label only: the value is created without a
  /// debug name, so no lookup by name can ever claim it, and a reader receives the handle instead.
  template <typename Tag>
  Value<Tag> local() const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(
        ir, ir->CreateValue(TagTraits<Tag>::kType, Precision::High, IRValueKind::Local, ""));
  }

  /// A varying of the tag's type both stages read and write. A varying is an interface value, so its
  /// name is a real key: the declaration table resolves it and a repeat registration returns the
  /// same value.
  template <typename Tag>
  Value<Tag> varying(const std::string& name, bool isFlat = false) const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(ir, ir->AddVarying({name, TagTraits<Tag>::kType, Precision::High, 0,
                                                isFlat}));
  }

  /// The coordinate varying a coord transform publishes: a perspective transform carries a Float3
  /// and an affine one a Float2, so the caller states the fact and never the type.
  Value<Float2> affineVarying(const std::string& name) const;
  Value<Float3> perspVarying(const std::string& name) const;

  // ── Reads ─────────────────────────────────────────────────────────────────────────────────
  /// The attribute a geometry processor declared. A missing declaration reports through the builder
  /// and yields the invalid handle; no same-named local is minted in its place.
  Value<Float2> attribute(const ShaderVar& var) const;

  /// One sampler the stage declared, typed as the 2D reader.
  Value<Texture2D> sampler(size_t index) const;

  /// One texture read at the coordinate, with the sampler's channel selection applied.
  Value<Float4> read(Value<Texture2D> sampler, Value<Float2> coord) const;

  /// The subset clamps that precede a texture read: the strict constraint first, then the draw
  /// subset. The coordinate passes through when neither applies.
  Value<Float2> clampToSubsets(Value<Float2> coord, Value<Float4> strictSubset,
                               Value<Float4> drawSubset) const;

  /// The 2D coordinate at one coord transform: a perspective varying divides xy/zz here, so no
  /// processor branches on Float2 versus Float3.
  Value<Float2> coord(size_t index) const;

  /// The same projection as coord(), minted into a named local so a reader that samples through it
  /// registers a defined value. The two are not interchangeable.
  Value<Float2> perspCoord(size_t index) const;

  /// The coordinate a parent supplies in place of the processor's own first transformed coordinate.
  /// Optional: a top-level processor has none, and asking yields the invalid handle without a report.
  Value<Float2> coordOverride() const;

  /// The strict subset a geometry processor published. Optional, like coordOverride().
  Value<Float4> strictSubset() const;

  // ── Constants ──────────────────────────────────────────────────────────────────────────────
  /// The constant vec4(0) an absent optional takes.
  Value<Float4> zero() const;
  /// The constant vec4(1) a chain's head takes.
  Value<Float4> one() const;
  Value<Float1> constant(float value) const;
  Value<Int1> constant(int32_t value) const;

  // ── Construction ───────────────────────────────────────────────────────────────────────────
  /// A vector assembled from its components; the component count is the method's, so a short or
  /// long argument list fails the compile.
  Value<Float2> vec2(Value<Float1> x, Value<Float1> y) const;
  Value<Float3> vec3(Value<Float1> x, Value<Float1> y, Value<Float1> z) const;
  Value<Float4> vec4(Value<Float1> x, Value<Float1> y, Value<Float1> z, Value<Float1> w) const;

  // ── Outputs ────────────────────────────────────────────────────────────────────────────────
  /// Writes the stage's color output the fragment and xfer stages share.
  void out(Value<Float4> color) const;

  /// Writes the coverage output, splatted to vec4.
  void outCoverage(Value<Float1> coverage) const;

  /// Writes the coverage output a vec4 source already fills.
  void outCoverage4(Value<Float4> coverage) const;

  /// Writes the clip-space position the vertex stage stores.
  void position(Value<Float4> clipSpace) const;

  /// Moves the emission to the fragment stage: the tail of every geometry processor writes the
  /// fragment outputs, and the varying stores above must stay in the vertex stage.
  void toFragment() const;

  // ── Failure ────────────────────────────────────────────────────────────────────────────────
  /// Whether the emission already failed. A processor checks this once at its end instead of
  /// guarding every accessor call.
  bool failed() const;

  /// Records a failure reason. The first reason wins, so the earliest fault stays the reported one.
  void fail(std::string reason) const;

  /// The raw facts the accessors read. The fields stay public because a stage's argument struct
  /// fills them in place; no processor writes them.
  ValueID input = INVALID_VALUE_ID;
  ValueID inputCoverage = INVALID_VALUE_ID;
  ValueID output = INVALID_VALUE_ID;
  ValueID colorOutput = INVALID_VALUE_ID;
  ValueID coverageOutput = INVALID_VALUE_ID;
  ValueID subset = INVALID_VALUE_ID;
  ValueID coordinateOverride = INVALID_VALUE_ID;
  ValueID destinationColor = INVALID_VALUE_ID;
  bool isCoverage = false;
  const CoordValue* coords = nullptr;
  size_t coordCount = 0;
  const SamplerHandle* samplers = nullptr;
  size_t samplerCount = 0;
  const std::vector<ValueID>* samplerValues = nullptr;
};

}  // namespace tgfx
