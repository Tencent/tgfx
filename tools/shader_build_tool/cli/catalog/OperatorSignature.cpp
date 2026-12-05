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

#include <cstdlib>
#include <set>
#include <string>
#include <vector>
#include "cli/catalog/CatalogScan.h"
#include "cli/catalog/Dependency.h"
#include "cli/catalog/OperatorSignature.h"
#include "core/GlslTypeTable.h"

namespace tgfx {

bool DeriveOperatorParams(const CatalogEntry& entry, std::string* returnType,
                          std::vector<OperatorParamInfo>* params, std::string* error) {
  // The signature is parsed here rather than through SignatureParams: that helper's contract
  // (the marker folded into the type tail, the name stripped) serves the dummy-main call
  // builder, and its last-space split mis-splits the real files' trailing-marker spelling
  // ("sampler2D tex /*@in*/" becomes an empty name). The operator pipeline reads the raw
  // parameter list itself: split on commas, strip every marker wherever it sits, split type
  // and name on the first space.
  const auto nameAt = entry.source.find(entry.name + "(");
  const auto open = entry.source.find('(', nameAt);
  const auto close = entry.source.find(')', open);
  if (nameAt == std::string::npos || open == std::string::npos || close == std::string::npos) {
    *error = entry.name + ": the signature is unreadable";
    return false;
  }
  // The return type: the last token before the function name.
  const auto typeEnd = entry.source.find_last_not_of(" \t\n", nameAt - 1);
  if (typeEnd != std::string::npos) {
    const auto typeBegin = entry.source.find_last_of(" \t\n", typeEnd);
    *returnType = entry.source.substr(typeBegin + 1, typeEnd - typeBegin);
  }
  if (returnType->empty()) {
    *error = entry.name + ": the return type is unreadable";
    return false;
  }
  const std::string list = entry.source.substr(open + 1, close - open - 1);
  size_t start = 0;
  while (start <= list.size()) {
    size_t end = list.find(',', start);
    if (end == std::string::npos) {
      end = list.size();
    }
    std::string item = list.substr(start, end - start);
    start = end + 1;
    // A stray parameter annotation from the retired role model is dropped rather than read: the
    // signature carries no roles, the call site decides every parameter's source.
    size_t markerAt = item.find("/*@in*/");
    while (markerAt != std::string::npos) {
      item.erase(markerAt, 7);
      markerAt = item.find("/*@in*/");
    }
    const auto first = item.find_first_not_of(" \t\n");
    const auto last = item.find_last_not_of(" \t\n");
    if (first == std::string::npos) {
      continue;
    }
    item = item.substr(first, last - first + 1);
    uint32_t arrayCount = 0;
    if (!item.empty() && item.back() == ']') {
      const auto bracket = item.rfind('[');
      if (bracket == std::string::npos) {
        *error = entry.name + ": the parameter '" + item + "' has an unreadable array length";
        return false;
      }
      arrayCount = static_cast<uint32_t>(std::atoi(item.c_str() + bracket + 1));
      if (arrayCount == 0) {
        *error = entry.name + ": the parameter '" + item + "' has an invalid array length";
        return false;
      }
      item = item.substr(0, bracket);
      const auto trim = item.find_last_not_of(" \t");
      item = trim == std::string::npos ? "" : item.substr(0, trim + 1);
    }
    // Split on the last space: the type may carry a precision qualifier ("highp vec2"), which
    // stays part of the type; the name is always the final token.
    const auto space = item.find_last_of(" \t");
    if (space == std::string::npos || space == 0 || space + 1 >= item.size()) {
      *error = entry.name + ": the parameter '" + item + "' needs a type and a name";
      return false;
    }
    std::string type = item.substr(0, space);
    const std::string name = item.substr(space + 1);
    if (name.find(' ') != std::string::npos || name.find('\t') != std::string::npos) {
      *error = entry.name + ": the parameter name '" + name + "' must be one token";
      return false;
    }
    // The array length may sit on the type ("vec4[17] kernelSlots") instead of the name.
    const auto typeBracket = type.find('[');
    if (typeBracket != std::string::npos) {
      if (arrayCount != 0) {
        *error = entry.name + ": the parameter '" + name + "' declares its array length twice";
        return false;
      }
      arrayCount = static_cast<uint32_t>(std::atoi(type.c_str() + typeBracket + 1));
      type = type.substr(0, typeBracket);
      const auto trim = type.find_last_not_of(" \t");
      type = trim == std::string::npos ? "" : type.substr(0, trim + 1);
    }
    // The precision qualifier is not part of the SLType spelling.
    for (const char* qualifier : {"highp ", "mediump ", "lowp "}) {
      if (type.rfind(qualifier, 0) == 0) {
        type = type.substr(std::string(qualifier).size());
        break;
      }
    }
    if (arrayCount > 0) {
      // Every parameter is passed as one value; a fixed-length array argument needs the
      // per-element lowering that lands with the blur batch.
      *error = entry.name + ": the array parameter '" + name + "' is not supported";
      return false;
    }
    // Every parameter travels as one value argument later, so the type set is checked here and
    // fails closed with the function named.
    if (SLTypeFromName(type) == SLType::Void) {
      const char* reason = UnsupportedGlslTypeReason(type);
      *error = entry.name + ": the parameter '" + name + "' has the type '" + type +
               (reason != nullptr ? std::string("', which this tool does not carry: ") + reason
                                  : std::string("', which is not a shader type this tool knows"));
      return false;
    }
    OperatorParamInfo param = {};
    param.type = type;
    param.name = name;
    param.arrayCount = arrayCount;
    params->push_back(std::move(param));
    if (end == list.size()) {
      break;
    }
  }
  return true;
}

bool CollectOperatorSignatures(const std::string& shaderDir,
                               std::vector<OperatorSignature>* signatures, std::string* error) {
  if (signatures == nullptr || error == nullptr) {
    return false;
  }
  std::vector<CatalogEntry> entries = {};
  if (!CollectCatalogEntries(shaderDir, &entries, error)) {
    return false;
  }
  for (const auto& entry : entries) {
    if (entry.opName.empty()) {
      continue;
    }
    OperatorSignature signature = {};
    signature.opName = entry.opName;
    signature.functionName = entry.name;
    signature.stage = entry.opStage;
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
    if (!CollectMslOrder(entries, entry, &closureDone, &closureOrdered, error)) {
      return false;
    }
    for (const auto* dependency : closureOrdered) {
      if (!dependency->path.empty()) {
        signature.includes.push_back(dependency->path);
      }
    }
    signatures->push_back(std::move(signature));
  }
  return true;
}

}  // namespace tgfx
