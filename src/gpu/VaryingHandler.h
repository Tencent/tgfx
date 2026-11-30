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

#include <vector>
#include "gpu/ShaderVar.h"
#include "gpu/SLType.h"
#include "gpu/ir/CoordValue.h"
#include "gpu/ir/ValueRef.h"
#include "tgfx/gpu/ShaderStage.h"

namespace tgfx {
class ProgramBuilder;

class Varying {
 public:
  const std::string& vsOut() const {
    return _name;
  }

  const std::string& fsIn() const {
    return _name;
  }

  const std::string& name() const {
    return _name;
  }

  SLType type() const {
    return _type;
  }

  VaryingID id() const {
    return _id;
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
  VaryingID _id = INVALID_VARYING;
  ValueID _value = INVALID_VALUE_ID;
  bool _isFlat = false;

  friend class VaryingHandler;
};

class VaryingHandler {
 public:
  explicit VaryingHandler(ProgramBuilder* program) : programBuilder(program) {
  }

  virtual ~VaryingHandler() = default;

  Varying addVarying(const std::string& name, SLType type, bool isFlat = false);

  /**
   * Returns the varyings added so far, in declaration order. The bytecode route derives its
   * interface block from this list.
   */
  const std::vector<Varying>& getVaryings() const {
    return varyings;
  }

 private:
  std::vector<Varying> varyings;

  // This is not owned by the class
  ProgramBuilder* programBuilder;
};
}  // namespace tgfx
