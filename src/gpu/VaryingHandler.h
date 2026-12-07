/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include <string>
#include "gpu/SLType.h"
#include "gpu/ShaderVar.h"
#include "gpu/emit/OpValue.h"
#include "gpu/ir/ProgramIR.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {
class ProgramBuilder;

class Varying {
 public:
  const std::string& name() const {
    return _name;
  }

  SLType type() const {
    return _type;
  }

  /// The IR value this varying reads and writes: one id serves both stages, so the vertex
  /// store and the fragment read cannot drift onto different values.
  ValueID value() const {
    return _value;
  }

  bool isFlat() const {
    return _isFlat;
  }

 private:
  SLType _type = SLType::Void;
  std::string _name;
  ValueID _value = INVALID_VALUE_ID;
  bool _isFlat = false;

  friend class VaryingHandler;
};

class VaryingHandler {
 public:
  explicit VaryingHandler(ProgramBuilder* program) : programBuilder(program) {
  }

  Varying addVarying(const std::string& name, SLType type, bool isFlat = false);

  /// The same declaration with the width stated by the call site, so a processor names the shape
  /// it wants instead of the IR enum that carries it.
  Varying addVarying(const std::string& name, Float1, bool isFlat = false) {
    return addVarying(name, SLType::Float, isFlat);
  }
  Varying addVarying(const std::string& name, Float2, bool isFlat = false) {
    return addVarying(name, SLType::Float2, isFlat);
  }
  Varying addVarying(const std::string& name, Float3, bool isFlat = false) {
    return addVarying(name, SLType::Float3, isFlat);
  }
  Varying addVarying(const std::string& name, Float4, bool isFlat = false) {
    return addVarying(name, SLType::Float4, isFlat);
  }

 private:
  // This is not owned by the class
  ProgramBuilder* programBuilder;
};
}  // namespace tgfx
