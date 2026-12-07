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

#include <cstddef>
#include <vector>
#include "gpu/SLType.h"
#include "gpu/SamplerHandle.h"
#include "gpu/emit/OpValue.h"
#include "gpu/ir/CoordValue.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

/// The typed view of one fragment processor's emission. A processor that reads its inputs through
/// the accessors below and writes its one output through out() names no value id and no type
/// spelling, and it needs no entry guard: a missing input or output reports through the builder
/// from the accessor that asked for it.
///
/// Every accessor creates exactly the nodes the raw fields created, so migrating a processor
/// leaves the IR node sequence unchanged. That is the property the migration is verified against.
class FPEmit {
 public:
  FPEmit() = default;
  /// The coord and sampler providers arrive as their contiguous storage and count: the provider
  /// itself is a template over a processor member function, so a view that only reads the parent's
  /// own inputs takes the plain arrays instead.
  FPEmit(ProgramIRBuilder* builder, ValueID input, ValueID output, ValueID subset,
         ValueID coordinateOverride, bool isCoverage, const CoordValue* coords, size_t coordCount,
         const SamplerHandle* samplers, size_t samplerCount,
         const std::vector<ValueID>* samplerValues)
      : ir(builder), input_(input), output_(output), subset_(subset),
        coordinateOverride_(coordinateOverride), isCoverage_(isCoverage), coords_(coords),
        coordCount_(coordCount), samplers_(samplers), samplerCount_(samplerCount),
        samplerValues_(samplerValues) {
  }

  /// The input color. A missing value reports through the builder and yields the invalid handle.
  Value<Float4> input() const;

  /// The input color, or the constant vec4(1) when this processor starts a chain.
  Value<Float4> inputOrWhite() const;

  /// The constant vec4(0) an absent optional takes.
  Value<Float4> zero() const;

  /// The constant vec4(1) a chain's head takes.
  Value<Float4> one() const;

  /// The fragment's framebuffer coordinate, xy.
  Value<Float2> fragCoord() const;

  /// The 2D coordinate at one coord transform: a perspective varying divides xy/zz here, so no
  /// processor branches on Float2 versus Float3.
  Value<Float2> coord(size_t index) const;

  /// The 2D coordinate at one coord transform, perspective divided into a named local so a reader
  /// that samples through it registers a defined value. coord() returns the same projection as an
  /// inline expression; this one mints the local, and the two are not interchangeable.
  Value<Float2> perspCoord(size_t index) const;

  /// The coordinate a parent supplies in place of the processor's own first transformed coordinate.
  /// Optional: a top-level processor has none, and asking yields the invalid handle without a
  /// report.
  Value<Float2> coordOverride() const;

  /// The strict subset a geometry processor published. Optional: the invalid handle when it
  /// published none, without a report.
  Value<Float4> strictSubset() const;

  /// One of the samplers this processor declared, typed as the 2D reader.
  Value<Texture2D> sampler(size_t index) const;

  /// A vector assembled from its components; the component count is the method's, so a short or
  /// long argument list fails the compile.
  Value<Float2> vec2(Value<Float1> x, Value<Float1> y) const;
  Value<Float3> vec3(Value<Float1> x, Value<Float1> y, Value<Float1> z) const;
  Value<Float4> vec4(Value<Float1> x, Value<Float1> y, Value<Float1> z, Value<Float1> w) const;

  /// The tag's vector or matrix with the scalar in every component.
  template <typename Tag>
  Value<Tag> splat(Value<Float1> scalar) const {
    const size_t width = SLTypeComponentCount(TagTraits<Tag>::kType);
    std::vector<ValueID> operands(width, scalar.id());
    return Value<Tag>::Make(ir, ir->CreateConstruct(TagTraits<Tag>::kType, operands));
  }

  /// Writes the stage's color output; the one tail a fragment processor has.
  void out(Value<Float4> color);

  /// Replaces the coordinate a parent supplies in place of this processor's own first transformed
  /// coordinate. A child emission assigns it after this view was constructed, so the caller must go
  /// through EmitArgs::setCoordinateOverride, which updates the raw field and this view together.
  void setCoordinateOverride(ValueID override);

  /// Whether this processor sits on the coverage leg of a chain.
  bool isCoverage() const {
    return isCoverage_;
  }

  /// The builder the typed entry points create their nodes through. The generated operator glue
  /// takes it as its first argument, so a processor still names it in that one position.
  ProgramIRBuilder* ir = nullptr;

 private:
  ValueID input_ = INVALID_VALUE_ID;
  ValueID output_ = INVALID_VALUE_ID;
  ValueID subset_ = INVALID_VALUE_ID;
  ValueID coordinateOverride_ = INVALID_VALUE_ID;
  bool isCoverage_ = false;
  const CoordValue* coords_ = nullptr;
  size_t coordCount_ = 0;
  const SamplerHandle* samplers_ = nullptr;
  size_t samplerCount_ = 0;
  const std::vector<ValueID>* samplerValues_ = nullptr;
};

}  // namespace tgfx
