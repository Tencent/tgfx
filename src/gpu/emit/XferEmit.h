/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <vector>
#include "gpu/SamplerHandle.h"
#include "gpu/emit/OpValue.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

namespace detail {
/// The raw facts of one xfer emission. XferProcessor::EmitArgs derives from this and adds the
/// typed view, so the view can read the fields through a base pointer without knowing the derived
/// struct, which breaks the include cycle between the two headers.
struct XferEmitArgs {
  ProgramIRBuilder* irBuilder = nullptr;
  ValueID inputColorValue = INVALID_VALUE_ID;
  ValueID inputCoverageValue = INVALID_VALUE_ID;
  ValueID outputValue = INVALID_VALUE_ID;
  const std::vector<ValueID>* samplerValues = nullptr;
};
}  // namespace detail

/// The typed view of one xfer processor's emission. The view reads the args it was handed when an
/// accessor is called, never a copy taken at construction: the program builder fills the sampler
/// table in after the args exist. A processor that goes through these accessors names no value id,
/// and a missing input or output reports through the builder from the accessor that asked for it.
class XferEmit {
 public:
  XferEmit() = default;
  XferEmit(ProgramIRBuilder* builder, const detail::XferEmitArgs* args) : ir(builder), args_(args) {
  }

  /// The source color, or the constant vec4(1) when the draw has no color processor.
  Value<Float4> inputColorOrWhite() const;

  /// The source coverage, or the constant vec4(1) when the draw has no coverage processor.
  Value<Float4> inputCoverageOrWhite() const;

  /// The source coverage. A missing value reports through the builder and yields the invalid handle.
  Value<Float4> inputCoverage() const;

  /// The constant vec4(0) an absent optional takes.
  Value<Float4> zero() const;

  /// The constant vec4(1) a chain's head takes.
  Value<Float4> one() const;

  /// The fragment's framebuffer coordinate, xy.
  Value<Float2> fragCoord() const;

  /// The IR value of one sampler this stage declared, or the invalid id when it was never declared.
  ValueID samplerValue(SamplerHandle handle) const;
  /// The destination color as the framebuffer fetch reads it: a named local the shell binds.
  Value<Float4> destinationColor() const;

  /// Drops the fragment when the coverage chain reads zero, so a premultiplied transparent source
  /// leaves the destination untouched.
  void discard(Value<Float4> coverage) const;

  /// Writes the stage's color output.
  void out(Value<Float4> color) const;

  /// The builder the typed entry points create their nodes through.
  ProgramIRBuilder* ir = nullptr;

 private:
  const detail::XferEmitArgs* args_ = nullptr;
};

}  // namespace tgfx
