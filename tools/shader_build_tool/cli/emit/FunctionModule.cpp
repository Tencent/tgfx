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
#include <set>
#include <string>
#include <vector>
#include "cli/catalog/Dependency.h"
#include "cli/catalog/Signature.h"

namespace tgfx {

namespace {

/// The statement a dummy main runs to keep one function reachable. A struct-returning function (the
/// multi-result form WGSL needs) has no vec4 spelling, so the call happens for its side effect on
/// the module and the dummy output stays independent of it.
std::string DummyCallStatement(const std::string& returnType, const std::string& name,
                               const std::string& arguments) {
  std::string prefix = {};
  std::string suffix = {};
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
    return "  " + name + "(" + arguments + ");\n  tgfxDummyOut = vec4(0.0);\n";
  }
  return "  tgfxDummyOut = " + prefix + name + "(" + arguments + ")" + suffix + ";\n";
}

/// One function's dummy call: the argument list, the sampler uniforms it needs and the locals its
/// out parameters need. A sampler takes a module-level uniform, so its name is unique across the
/// catalog when several functions declare a parameter of the same name.
bool BuildDummyCall(const CatalogEntry& entry, const std::string& samplerPrefix,
                    std::vector<std::string>* samplers, std::vector<std::string>* locals,
                    std::string* arguments, std::string* returnType, std::string* error) {
  ParsedSignature signature = {};
  if (!ParseSignature(entry.source, entry.name, &signature, error)) {
    return false;
  }
  *returnType = signature.returnType;
  for (size_t index = 0; index < signature.params.size(); ++index) {
    const auto& param = signature.params[index];
    std::string argument = {};
    if (!DummyCallArgument(param, samplers, locals, &argument, error)) {
      return false;
    }
    if (param.type.rfind("sampler", 0) == 0) {
      // DummyCallArgument named the uniform after the parameter; the catalog module carries every
      // function at once, so the name takes the function's prefix to stay unique.
      samplers->back() = samplerPrefix + param.name;
      argument = samplers->back();
    }
    if (index > 0) {
      *arguments += ", ";
    }
    *arguments += argument;
  }
  return true;
}

}  // namespace

std::string BuildFunctionModuleGLSL(const CatalogEntry& entry,
                                    const std::vector<const CatalogEntry*>& ordered,
                                    const std::string& defines, std::string* error) {
  std::vector<std::string> samplers = {};
  std::vector<std::string> locals = {};
  std::string arguments = {};
  std::string returnType = {};
  if (!BuildDummyCall(entry, "", &samplers, &locals, &arguments, &returnType, error)) {
    return "";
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
  text += "\nlayout(location = 0) out vec4 tgfxDummyOut;\nvoid main() {\n";
  for (const auto& local : locals) {
    text += "  " + local + "\n";
  }
  text += DummyCallStatement(returnType, entry.name, arguments);
  text += "}\n";
  return text;
}

std::string BuildCatalogModuleGLSL(const std::vector<CatalogEntry>& entries,
                                   const std::string& defines, std::string* error) {
  // One dependency order for the whole catalog: every source appears once, callees before callers.
  std::set<std::string> done = {};
  std::vector<const CatalogEntry*> ordered = {};
  for (const auto& entry : entries) {
    if (!CollectDependencyOrder(entries, entry, &done, &ordered, error)) {
      return "";
    }
  }

  std::vector<std::string> samplers = {};
  std::vector<std::string> calls = {};
  for (const auto* entry : ordered) {
    std::vector<std::string> entrySamplers = {};
    std::vector<std::string> locals = {};
    std::string arguments = {};
    std::string returnType = {};
    if (!BuildDummyCall(*entry, entry->name + "_", &entrySamplers, &locals, &arguments, &returnType,
                        error)) {
      return "";
    }
    samplers.insert(samplers.end(), entrySamplers.begin(), entrySamplers.end());
    // Each call sits in its own block, so the locals two functions declare under the same
    // parameter name stay apart.
    std::string call = "  {\n";
    for (const auto& local : locals) {
      call += "  " + local + "\n";
    }
    call += DummyCallStatement(returnType, entry->name, arguments);
    call += "  }\n";
    calls.push_back(call);
  }

  std::string text = "#version 450\n";
  text += defines;
  for (size_t index = 0; index < samplers.size(); ++index) {
    text += "layout(set = 2, binding = " + std::to_string(index) + ") uniform sampler2D " +
            samplers[index] + ";\n";
  }
  for (const auto* entry : ordered) {
    text += entry->source;
    text += "\n";
  }
  text += "\nlayout(location = 0) out vec4 tgfxDummyOut;\nvoid main() {\n";
  for (const auto& call : calls) {
    text += call;
  }
  text += "}\n";
  return text;
}

}  // namespace tgfx
