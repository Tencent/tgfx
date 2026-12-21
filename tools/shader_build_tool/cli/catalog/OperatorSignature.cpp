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

#include "cli/catalog/OperatorSignature.h"
#include <set>
#include <string>
#include <vector>
#include "cli/catalog/CatalogSource.h"
#include "cli/catalog/Dependency.h"
#include "cli/catalog/Signature.h"
#include "compile/GlslTypeTable.h"

namespace tgfx {

bool DeriveOperatorParams(const CatalogEntry& entry, std::string* returnType,
                          std::vector<OperatorParamInfo>* params, std::string* error) {
  // The syntax comes from the shared parser; the checks below are the operator ABI's, not the
  // grammar's. A helper may take a bool or return a struct, but an operator's parameters are
  // passed as single values whose types the offline SPIR-V modules can declare, so anything else
  // fails here with the function named.
  ParsedSignature signature = {};
  if (!ParseSignature(entry.source, entry.name, &signature, error)) {
    return false;
  }
  *returnType = signature.returnType;
  for (const auto& param : signature.params) {
    if (param.isOutput) {
      *error = entry.name + ": the parameter '" + param.name +
               "' is an output, which an operator signature cannot carry";
      return false;
    }
    if (param.arrayCount > 0) {
      // Every parameter is passed as one value; a fixed-length array argument needs the
      // per-element lowering that lands with the blur batch.
      *error = entry.name + ": the array parameter '" + param.name + "' is not supported";
      return false;
    }
    if (SLTypeFromName(param.type) == SLType::Void) {
      const char* reason = UnsupportedGlslTypeReason(param.type);
      *error = entry.name + ": the parameter '" + param.name + "' has the type '" + param.type +
               (reason != nullptr ? std::string("', which this tool does not carry: ") + reason
                                  : std::string("', which is not a shader type this tool knows"));
      return false;
    }
    OperatorParamInfo info = {};
    info.type = param.type;
    info.name = param.name;
    params->push_back(std::move(info));
  }
  return true;
}

bool CollectOperatorSignatures(const std::vector<CatalogEntry>& entries,
                               std::vector<OperatorSignature>* signatures, std::string* error) {
  if (signatures == nullptr || error == nullptr) {
    return false;
  }
  for (const auto& entry : entries) {
    if (entry.opName.empty()) {
      continue;
    }
    OperatorSignature signature = {};
    signature.opName = entry.opName;
    signature.opLine = entry.opLine;
    signature.functionName = entry.name;
    signature.stage = entry.opStage;
    // The generated table spells the stage as an enum and the glue header quotes it verbatim, so
    // these two values are the whole domain: anything else would silently become a fragment
    // operator.
    if (signature.stage != "vertex" && signature.stage != "fragment") {
      *error =
          entry.name + ": the stage must be 'vertex' or 'fragment', not '" + signature.stage + "'";
      return false;
    }
    if (!DeriveOperatorParams(entry, &signature.returnType, &signature.params, error)) {
      return false;
    }
    // The generated parameter table is a C array, and a zero-length one is ill-formed: an operator
    // with no parameters would emit a header that cannot compile. Reject it while the .inc line is
    // still known.
    if (signature.params.empty()) {
      *error = entry.name + ": an operator needs at least one parameter";
      return false;
    }
    // The module sources: the dependency closure in compile order (callees before callers), the
    // same order the MSL module builder uses, so the manifest's includes always compile.
    std::set<std::string> closureDone = {};
    std::vector<const CatalogEntry*> closureOrdered = {};
    if (!CollectDependencyOrder(entries, entry, &closureDone, &closureOrdered, error)) {
      return false;
    }
    for (const auto* dependency : closureOrdered) {
      // Include helper effects. Treat sampler parameters conservatively even for target variants.
      auto source = CompactFunctionSource(dependency->source);
      for (auto token : {"dFdx", "dFdy", "fwidth", "sampler", "texture("}) {
        if (source.find(token) != std::string::npos) {
          signature.requiresUniformExecution = true;
        }
      }
      signature.resultMayVary |=
          signature.requiresUniformExecution || source.find("gl_FragCoord") != std::string::npos;
      if (!dependency->path.empty()) {
        signature.includes.push_back(dependency->path);
      }
    }
    signatures->push_back(std::move(signature));
  }
  return true;
}

}  // namespace tgfx
