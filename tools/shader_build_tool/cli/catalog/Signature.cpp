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

std::vector<std::pair<std::string, std::string>> SignatureParams(const std::string& source,
                                                                const std::string& name) {
  std::vector<std::pair<std::string, std::string>> params = {};
  const auto nameAt = source.find(name + "(");
  if (nameAt == std::string::npos) {
    return params;
  }
  const auto open = source.find('(', nameAt);
  const auto close = source.find(')', open);
  if (open == std::string::npos || close == std::string::npos) {
    return params;
  }
  std::string list = source.substr(open + 1, close - open - 1);
  size_t start = 0;
  while (start <= list.size()) {
    size_t end = list.find(',', start);
    if (end == std::string::npos) {
      end = list.size();
    }
    std::string item = list.substr(start, end - start);
    const auto first = item.find_first_not_of(" \t\n");
    const auto last = item.find_last_not_of(" \t\n");
    if (first != std::string::npos) {
      item = item.substr(first, last - first + 1);
      const auto space = item.find_last_of(" \t\n");
      if (space != std::string::npos) {
        std::string name = item.substr(space + 1);
        std::string type = item.substr(0, space);
        // An array parameter: the name may carry the count ("scales[8]") or the type may
        // ("vec4[8]"). Extract the count and normalize both.
        size_t arrayCount = 0;
        const auto nameBracket = name.find('[');
        if (nameBracket != std::string::npos) {
          arrayCount = static_cast<size_t>(std::atoi(name.c_str() + nameBracket + 1));
          name = name.substr(0, nameBracket);
        }
        const auto typeBracket = type.find('[');
        if (typeBracket != std::string::npos && arrayCount == 0) {
          arrayCount = static_cast<size_t>(std::atoi(type.c_str() + typeBracket + 1));
        }
        type = type.substr(0, typeBracket == std::string::npos ? type.size() : typeBracket);
        if (arrayCount > 0) {
          type += "[" + std::to_string(arrayCount) + "]";
        }
        // A trailing /*@in*/ marks a call argument; strip it and remember it as a prefix.
        const auto marker = name.find("/*@in*/");
        if (marker != std::string::npos) {
          name = name.substr(0, marker);
          const auto trim = name.find_last_not_of(" \t");
          name = (trim == std::string::npos) ? "" : name.substr(0, trim + 1);
          type += " /*@in*/";
        }
        params.emplace_back(type, name);
      }
    }
    if (end == list.size()) {
      break;
    }
    start = end + 1;
  }
  return params;
}

std::string ReturnTypeOf(const std::string& source, const std::string& name) {
  const auto nameAt = source.find(name + "(");
  if (nameAt == std::string::npos) {
    return "";
  }
  const size_t lineStart = source.rfind('\n', nameAt);
  const size_t begin = lineStart == std::string::npos ? 0 : lineStart + 1;
  std::istringstream words(source.substr(begin, nameAt - begin));
  std::string word;
  std::string type;
  while (words >> word) {
    if (word == "highp" || word == "mediump" || word == "lowp") {
      continue;
    }
    type = word;
  }
  return type;
}

bool DummyCallArgument(const std::string& typeWithMarker, const std::string& name,
                       std::vector<std::string>* samplerNames, std::vector<std::string>* locals,
                       std::string* argument, std::string* error) {
  std::string raw = typeWithMarker;
  const auto marker = raw.find("/*@in*/");
  if (marker != std::string::npos) {
    raw = raw.substr(0, marker);
  }
  const auto trimEnd = raw.find_last_not_of(" \t");
  if (trimEnd == std::string::npos) {
    *error = name + ": unreadable parameter type";
    return false;
  }
  raw = raw.substr(0, trimEnd + 1);
  // The marker form may leave the parameter name glued to the type ("sampler2D planeY"), and a
  // precision qualifier may precede the type; the type is the first token and the name the last.
  std::string type = raw;
  std::string argumentName = name;
  bool writesOutput = false;
  std::vector<std::string> tokens = {};
  std::istringstream words(raw);
  std::string word;
  while (words >> word) {
    if (word == "highp" || word == "mediump" || word == "lowp") {
      continue;
    }
    if (word == "out" || word == "inout") {
      writesOutput = true;
      continue;
    }
    if (word == "in") {
      continue;
    }
    tokens.push_back(word);
  }
  if (!tokens.empty()) {
    type = tokens.front();
    if (tokens.size() > 1) {
      argumentName = tokens.back();
    }
  }
  size_t arrayCount = 0;
  const auto bracket = type.find('[');
  std::string base = type;
  if (bracket != std::string::npos) {
    arrayCount = static_cast<size_t>(std::atoi(type.c_str() + bracket + 1));
    base = type.substr(0, bracket);
  }
  if (base.rfind("sampler", 0) == 0) {
    samplerNames->push_back(argumentName);
    *argument = argumentName;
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
    *error = name + ": unsupported parameter type " + base;
    return false;
  }
  std::string value = scalar;
  if (arrayCount > 0) {
    std::string elements = {};
    for (size_t index = 0; index < arrayCount; ++index) {
      if (index > 0) {
        elements += ", ";
      }
      elements += scalar;
    }
    value = base + "[" + std::to_string(arrayCount) + "](" + elements + ")";
  }
  if (writesOutput) {
    // An out parameter needs an lvalue: the dummy main declares one local per such parameter.
    locals->push_back(type + " " + argumentName + " = " + value + ";");
    *argument = argumentName;
    return true;
  }
  *argument = value;
  return true;
}

}  // namespace tgfx
