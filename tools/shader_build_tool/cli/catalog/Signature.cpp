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
#include <sstream>
#include <string>
#include <vector>
#include "cli/catalog/Signature.h"

namespace tgfx {
namespace {

bool IsQualifier(const std::string& word) {
  return word == "highp" || word == "mediump" || word == "lowp" || word == "in" || word == "out" ||
         word == "inout";
}

std::string Trim(const std::string& text) {
  const auto first = text.find_first_not_of(" \t\n");
  if (first == std::string::npos) {
    return {};
  }
  const auto last = text.find_last_not_of(" \t\n");
  return text.substr(first, last - first + 1);
}

/// Reads the trailing "[N]" of a parameter or type spelling. Returns false when the bracket carries
/// no positive length.
bool ReadArrayLength(const std::string& text, size_t bracket, uint32_t* length) {
  const auto close = text.find(']', bracket + 1);
  if (close == std::string::npos || close + 1 != text.size()) {
    return false;
  }
  const auto count = static_cast<uint32_t>(std::atoi(text.c_str() + bracket + 1));
  if (count == 0) {
    return false;
  }
  *length = count;
  return true;
}

}  // namespace

bool ParseSignature(const std::string& source, const std::string& name, ParsedSignature* signature,
                    std::string* error) {
  const auto nameAt = source.find(name + "(");
  if (nameAt == std::string::npos) {
    *error = name + ": the signature is unreadable";
    return false;
  }
  // The return type: the last token before the function name, precision qualifiers dropped.
  const size_t lineStart = source.rfind('\n', nameAt);
  const size_t begin = lineStart == std::string::npos ? 0 : lineStart + 1;
  std::istringstream head(source.substr(begin, nameAt - begin));
  std::string word;
  std::string returnType;
  while (head >> word) {
    if (word == "highp" || word == "mediump" || word == "lowp") {
      continue;
    }
    returnType = word;
  }
  if (returnType.empty()) {
    *error = name + ": the return type is unreadable";
    return false;
  }
  signature->returnType = returnType;
  const auto open = source.find('(', nameAt);
  const auto close = source.find(')', open);
  if (open == std::string::npos || close == std::string::npos) {
    *error = name + ": the parameter list is unreadable";
    return false;
  }
  const std::string list = source.substr(open + 1, close - open - 1);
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
    item = Trim(item);
    if (item.empty()) {
      continue;
    }
    ParsedParam param = {};
    // The array length may sit on the name ("scales[8]") or on the type ("vec4[8] scales").
    if (item.back() == ']') {
      const auto bracket = item.rfind('[');
      if (bracket == std::string::npos || !ReadArrayLength(item, bracket, &param.arrayCount)) {
        *error = name + ": the parameter '" + item + "' has an unreadable array length";
        return false;
      }
      item = Trim(item.substr(0, bracket));
    }
    // The name is the final token; every token before it belongs to the type.
    const auto space = item.find_last_of(" \t");
    if (space == std::string::npos || space == 0) {
      *error = name + ": the parameter '" + item + "' needs a type and a name";
      return false;
    }
    param.name = item.substr(space + 1);
    std::istringstream typeWords(item.substr(0, space));
    std::string type;
    while (typeWords >> word) {
      if (IsQualifier(word)) {
        param.isOutput = param.isOutput || word == "out" || word == "inout";
        continue;
      }
      if (!type.empty()) {
        type += ' ';
      }
      type += word;
    }
    const auto typeBracket = type.find('[');
    if (typeBracket != std::string::npos) {
      if (param.arrayCount != 0) {
        *error = name + ": the parameter '" + param.name + "' declares its array length twice";
        return false;
      }
      if (!ReadArrayLength(type, typeBracket, &param.arrayCount)) {
        *error = name + ": the parameter '" + param.name + "' has an unreadable array length";
        return false;
      }
      type = Trim(type.substr(0, typeBracket));
    }
    if (type.empty()) {
      *error = name + ": the parameter '" + param.name + "' has no type";
      return false;
    }
    param.type = type;
    signature->params.push_back(std::move(param));
    if (end == list.size()) {
      break;
    }
  }
  return true;
}

bool DummyCallArgument(const ParsedParam& param, std::vector<std::string>* samplerNames,
                       std::vector<std::string>* locals, std::string* argument, std::string* error) {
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
