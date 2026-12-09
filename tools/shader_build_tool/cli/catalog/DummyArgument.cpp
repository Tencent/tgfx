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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <string>
#include <vector>
#include "cli/catalog/Signature.h"

namespace tgfx {

bool DummyCallArgument(const ParsedParam& param, std::vector<std::string>* samplerNames,
                       std::vector<std::string>* locals, std::string* argument,
                       std::string* error) {
  const std::string& base = param.type;
  if (base.rfind("sampler", 0) == 0) {
    samplerNames->push_back(param.name);
    *argument = param.name;
    return true;
  }
  std::string scalar;
  if (base == "float" || base == "vec2" || base == "vec3" || base == "vec4" || base == "mat3" ||
      base == "mat4") {
    scalar = base + "(0.0)";
  } else if (base == "int" || base == "ivec2" || base == "ivec3" || base == "ivec4") {
    scalar = base + "(0)";
  } else if (base == "bool") {
    scalar = "false";
  } else if (base == "bvec2" || base == "bvec3" || base == "bvec4") {
    scalar = base + "(false)";
  } else {
    *error = param.name + ": unsupported parameter type " + base;
    return false;
  }
  std::string value = scalar;
  if (param.arrayCount > 0) {
    std::string elements = {};
    for (uint32_t index = 0; index < param.arrayCount; ++index) {
      if (index > 0) {
        elements += ", ";
      }
      elements += scalar;
    }
    value = base + "[" + std::to_string(param.arrayCount) + "](" + elements + ")";
  }
  if (param.isOutput) {
    // An out parameter needs an lvalue: the dummy main declares one local per such parameter.
    std::string declared = base;
    if (param.arrayCount > 0) {
      declared += "[" + std::to_string(param.arrayCount) + "]";
    }
    locals->push_back(declared + " " + param.name + " = " + value + ";");
    *argument = param.name;
    return true;
  }
  *argument = value;
  return true;
}

}  // namespace tgfx
