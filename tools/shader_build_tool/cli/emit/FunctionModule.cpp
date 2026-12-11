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

#include "cli/emit/FunctionModule.h"
#include <string>
#include <vector>
#include "cli/catalog/Signature.h"

namespace tgfx {

std::string BuildFunctionModuleGLSL(const CatalogEntry& entry,
                                    const std::vector<const CatalogEntry*>& ordered,
                                    const std::string& defines, std::string* error) {
  ParsedSignature signature = {};
  if (!ParseSignature(entry.source, entry.name, &signature, error)) {
    return "";
  }
  std::vector<std::string> samplers = {};
  std::vector<std::string> locals = {};
  std::string arguments = {};
  for (size_t index = 0; index < signature.params.size(); ++index) {
    std::string argument;
    if (!DummyCallArgument(signature.params[index], &samplers, &locals, &argument, error)) {
      return "";
    }
    if (index > 0) {
      arguments += ", ";
    }
    arguments += argument;
  }
  std::string text = "#version 450\n";
  text += defines;
  for (size_t index = 0; index < samplers.size(); ++index) {
    text += "layout(set = 2, binding = " + std::to_string(index) + ") uniform sampler2D " +
            samplers[index] + ";\n";
  }
  for (const auto* dependency : ordered) {
    text += dependency->source;
    text += "\n";
  }
  const std::string& returnType = signature.returnType;
  std::string prefix;
  std::string suffix;
  // A struct-returning operator (the multi-result form WGSL needs) has no vec4 spelling, so the
  // wrapper calls it for its side effect on the module and ignores the value. The call keeps the
  // function reachable for the translator; the dummy output stays independent of it.
  bool discardResult = false;
  if (returnType == "float") {
    prefix = "vec4(";
    suffix = ")";
  } else if (returnType == "vec2") {
    prefix = "vec4(";
    suffix = ", 0.0, 0.0)";
  } else if (returnType == "vec3") {
    prefix = "vec4(";
    suffix = ", 0.0)";
  } else if (returnType == "vec4") {
    prefix = "vec4(";
    suffix = ")";
  } else {
    discardResult = true;
  }
  text += "\nlayout(location = 0) out vec4 tgfxDummyOut;\nvoid main() {\n";
  for (const auto& local : locals) {
    text += "  " + local + "\n";
  }
  if (discardResult) {
    text += "  " + entry.name + "(" + arguments + ");\n";
    text += "  tgfxDummyOut = vec4(0.0);\n}\n";
  } else {
    text += "  tgfxDummyOut = " + prefix + entry.name + "(" + arguments + ")" + suffix + ";\n}\n";
  }
  return text;
}

}  // namespace tgfx
