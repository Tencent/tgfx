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

#include <string>
#include "gpu/emit/OpValue.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

class ProgramBuilder;
class VaryingHandler;

/// The typed view of one geometry processor's emission. A processor that declares its uniforms
/// through vertexUniform() and writes its two outputs through outColor() / outCoverage() names no
/// value id and no type spelling.
///
/// Every accessor creates exactly the nodes the raw fields created, so migrating a processor
/// leaves the IR node sequence unchanged.
class GPEmit {
 public:
  GPEmit() = default;
  GPEmit(ProgramIRBuilder* builder, ValueID colorOutput, ValueID coverageOutput)
      : ir(builder), colorOutput_(colorOutput), coverageOutput_(coverageOutput) {
  }

  /// A vertex-stage uniform of the tag's type, declared under the current processor context.
  template <typename Tag>
  Value<Tag> vertexUniform(const std::string& name) const {
    if (ir == nullptr) {
      return {};
    }
    return Value<Tag>::Make(ir, ir->AddOpUniform(name, TagTraits<Tag>::kType, ShaderStage::Vertex));
  }

  /// Writes the color output the program builder minted for this stage.
  void outColor(Value<Float4> color) const;

  /// Writes the coverage output, splatted to vec4.
  void outCoverage(Value<Float1> coverage) const;

  /// Writes the coverage output a vec4 source already fills.
  void outCoverage4(Value<Float4> coverage) const;

  /// Moves the emission to the fragment stage: the tail of every geometry processor writes the
  /// fragment outputs, and the varying stores above must stay in the vertex stage.
  void toFragment() const;

  /// The builder the typed entry points create their nodes through. The generated operator glue
  /// takes it as its first argument, so a processor still names it in that one position.
  ProgramIRBuilder* ir = nullptr;
  /// The varying handler and program builder the emit helpers take; a processor that calls
  /// emitTransforms() or makes a sampler still names them.
  VaryingHandler* varyingHandler = nullptr;
  ProgramBuilder* programBuilder = nullptr;

 private:
  ValueID colorOutput_ = INVALID_VALUE_ID;
  ValueID coverageOutput_ = INVALID_VALUE_ID;
};

}  // namespace tgfx
