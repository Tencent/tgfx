/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3.0
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "compile/SamplerLayoutRewrite.h"
#include <algorithm>
#include <cctype>
#include <set>
#include <string>
#include <vector>
#include "gpu/ShaderBindingContract.h"

namespace tgfx {

#ifdef TGFX_SHADER_TOOL_HAS_TINT

namespace {

bool isIdentChar(char character) {
  return std::isalnum(static_cast<unsigned char>(character)) != 0 || character == '_';
}

bool isSpaceChar(char character) {
  return std::isspace(static_cast<unsigned char>(character)) != 0;
}

// Moves past any whitespace; returns the new position.
size_t skipSpaces(const std::string& text, size_t position) {
  while (position < text.size() && isSpaceChar(text[position])) {
    ++position;
  }
  return position;
}

bool matchesAt(const std::string& text, size_t position, const char* literal) {
  return text.compare(position, std::char_traits<char>::length(literal), literal) == 0;
}

/// One matched `layout(set = TEXTURE_DESCRIPTOR_SET, binding = ...) uniform sampler2D|CHAIN_LEAF_SAMPLER
/// <name>;` declaration: the text span and the sampler name.
struct SamplerDeclMatch {
  std::string binding;
  size_t start = 0;
  size_t end = 0;
  std::string name = {};
};

// Matches the declaration at `start`: the set number is the contract's texture set, the binding
// expression tolerates one level of parentheses (a preprocessor macro or "(4 + 1)"), and the type
// is one of the two combined-sampler spellings the sources use.
bool matchSamplerDecl(const std::string& source, size_t start, SamplerDeclMatch* match) {
  if (!matchesAt(source, start, "layout")) {
    return false;
  }
  size_t pos = skipSpaces(source, start + 6);
  if (pos >= source.size() || source[pos] != '(') {
    return false;
  }
  pos = skipSpaces(source, pos + 1);
  if (!matchesAt(source, pos, "set")) {
    return false;
  }
  pos = skipSpaces(source, pos + 3);
  if (pos >= source.size() || source[pos] != '=') {
    return false;
  }
  pos = skipSpaces(source, pos + 1);
  const std::string set = std::to_string(TEXTURE_DESCRIPTOR_SET);
  if (source.compare(pos, set.size(), set) != 0) {
    return false;
  }
  pos = skipSpaces(source, pos + set.size());
  if (pos >= source.size() || source[pos] != ',') {
    return false;
  }
  pos = skipSpaces(source, pos + 1);
  if (!matchesAt(source, pos, "binding")) {
    return false;
  }
  pos = skipSpaces(source, pos + 7);
  if (pos >= source.size() || source[pos] != '=') {
    return false;
  }
  pos = skipSpaces(source, pos + 1);
  const size_t bindingStart = pos;
  // The binding expression runs to the parenthesis that closes the layout: a parenthesized group
  // counts as one unit, everything else is copied until the closing paren.
  while (pos < source.size()) {
    if (source[pos] == '(') {
      const size_t close = source.find(')', pos + 1);
      if (close == std::string::npos) {
        return false;
      }
      pos = close + 1;
    } else if (source[pos] == ')') {
      break;
    } else {
      ++pos;
    }
  }
  match->binding = source.substr(bindingStart, pos - bindingStart);
  if (pos >= source.size() || source[pos] != ')') {
    return false;
  }
  pos = skipSpaces(source, pos + 1);
  if (!matchesAt(source, pos, "uniform")) {
    return false;
  }
  pos = skipSpaces(source, pos + 7);
  if (pos >= source.size() || !isSpaceChar(source[pos - 1])) {
    // `uniform\s+`: the word must be followed by whitespace, which skipSpaces above may have eaten.
    return false;
  }
  if (matchesAt(source, pos, "sampler2D")) {
    pos += 9;
  } else if (matchesAt(source, pos, "CHAIN_LEAF_SAMPLER")) {
    pos += 18;
  } else {
    return false;
  }
  const size_t nameStart = skipSpaces(source, pos);
  if (nameStart == pos) {
    return false;
  }
  size_t nameEnd = nameStart;
  while (nameEnd < source.size() && isIdentChar(source[nameEnd])) {
    ++nameEnd;
  }
  if (nameEnd == nameStart) {
    return false;
  }
  pos = skipSpaces(source, nameEnd);
  if (pos >= source.size() || source[pos] != ';') {
    return false;
  }
  match->start = start;
  match->end = pos + 1;
  match->name = source.substr(nameStart, nameEnd - nameStart);
  return true;
}

// Finds the next declaration at or after `from`; returns its end position or npos. A failed
// attempt advances one character, the same leftmost-first rule a pattern matcher applies.
size_t findNextSamplerDecl(const std::string& source, size_t from, SamplerDeclMatch* match) {
  size_t pos = from;
  while ((pos = source.find("layout", pos)) != std::string::npos) {
    if (matchSamplerDecl(source, pos, match)) {
      return match->end;
    }
    ++pos;
  }
  return std::string::npos;
}

std::vector<std::string> collectSamplerNames(const std::string& source) {
  std::vector<std::string> names = {};
  size_t position = 0;
  SamplerDeclMatch match = {};
  while (findNextSamplerDecl(source, position, &match) != std::string::npos) {
    names.push_back(match.name);
    position = match.end;
  }
  return names;
}

// Rewrites each combined-sampler declaration into the separated texture and sampler declarations
// the Vulkan GLSL dialect takes, reassigning bindings in declaration order (the SamplerBinding
// packing), mirroring the runtime JIT path (WebGPUShaderModule::preprocessGLSL) and the
// WebGPURenderPipeline bind-group expansion.
std::string replaceSamplerDecls(const std::string& source, bool preserveBindings,
                                const std::string& suffix) {
  std::string result = {};
  result.reserve(source.size() + 64);
  const std::string set = std::to_string(TEXTURE_DESCRIPTOR_SET);
  int index = 0;
  size_t last = 0;
  size_t position = 0;
  SamplerDeclMatch match = {};
  while (findNextSamplerDecl(source, position, &match) != std::string::npos) {
    result.append(source, last, match.start - last);
    const auto base =
        std::to_string(WEBGPU_TEXTURE_BINDING_START) + " + 2 * (" + match.binding + ")";
    const auto textureSlot =
        preserveBindings ? base : std::to_string(WEBGPU_TEXTURE_BINDING_START + 2 * index);
    const auto samplerSlot = preserveBindings
                                 ? base + " + 1"
                                 : std::to_string(WEBGPU_TEXTURE_BINDING_START + 2 * index + 1);
    ++index;
    const std::string textureDecl = "layout(set = " + set + ", binding = " + textureSlot +
                                    ") uniform texture2D " + match.name + ";";
    const std::string samplerDecl = "\nlayout(set = " + set + ", binding = " + samplerSlot +
                                    ") uniform sampler " + match.name + suffix + ";";
    result += textureDecl + samplerDecl;
    last = position = match.end;
  }
  result.append(source, last, source.size() - last);
  return result;
}

// Rewrites combined-sampler lookups to construct the combined sampler from its separated texture
// and sampler resources, which Vulkan GLSL supports directly. One pass over the text: the
// first argument of texture*, texelFetch and texelFetchOffset names the combined sampler.
std::string rewriteTextureLookups(const std::string& source,
                                  const std::vector<std::string>& samplerNames,
                                  const std::string& suffix) {
  static const std::set<std::string> lookups = {"texture",
                                                "textureSize",
                                                "textureQueryLod",
                                                "textureQueryLevels",
                                                "textureProj",
                                                "textureLod",
                                                "textureOffset",
                                                "texelFetch",
                                                "texelFetchOffset",
                                                "textureProjOffset",
                                                "textureLodOffset",
                                                "textureProjLod",
                                                "textureProjLodOffset",
                                                "textureGrad",
                                                "textureGradOffset",
                                                "textureProjGrad",
                                                "textureProjGradOffset",
                                                "textureGather",
                                                "textureGatherOffset",
                                                "textureGatherOffsets"};
  const std::set<std::string> known(samplerNames.begin(), samplerNames.end());
  std::string result = {};
  result.reserve(source.size());
  size_t position = 0;
  while (position < source.size()) {
    const size_t hit = source.find("tex", position);
    if (hit == std::string::npos) {
      break;
    }
    size_t open = hit + 3;
    while (open < source.size() && isIdentChar(source[open])) {
      ++open;
    }
    const auto function = source.substr(hit, open - hit);
    open = skipSpaces(source, open);
    if ((hit && isIdentChar(source[hit - 1])) || open == source.size() || source[open] != '(' ||
        lookups.count(function) == 0) {
      result.append(source, position, hit + 3 - position);
      position = hit + 3;
      continue;
    }
    const size_t nameStart = skipSpaces(source, open + 1);
    size_t nameEnd = nameStart;
    while (nameEnd < source.size() && isIdentChar(source[nameEnd])) {
      ++nameEnd;
    }
    const std::string name = source.substr(nameStart, nameEnd - nameStart);
    const size_t end = skipSpaces(source, nameEnd);
    if (!name.empty() && known.count(name) != 0 && end < source.size() &&
        (source[end] == ',' || source[end] == ')')) {
      result.append(source, position, open + 1 - position);
      result += "sampler2D(" + name + ", " + name + suffix + ")";
      position = end;
    } else {
      result.append(source, position, open + 1 - position);
      position = open + 1;
    }
  }
  result.append(source, position, source.size() - position);
  return result;
}

// WGSL has no combined image samplers, so functions taking one as a parameter need their
// signature split into separate texture and sampler parameters, and every call site needs the
// matching sampler argument appended at that parameter's position. Samplers may sit anywhere in
// the parameter list (the gradient LUT reader takes four after its scalar parameters), so the
// pass tracks positions rather than assuming the leading form.
struct SamplerParamFunction {
  std::string funcName;
  std::vector<size_t> samplerIndices = {};
};

struct SamplerScope {
  size_t start;
  std::vector<std::string> names;
};

std::vector<std::string> splitArguments(const std::string& arguments) {
  std::vector<std::string> result = {};
  std::string current = {};
  int depth = 0;
  for (const char character : arguments) {
    if (character == '(') {
      ++depth;
    } else if (character == ')') {
      --depth;
    }
    if (character == ',' && depth == 0) {
      result.push_back(current);
      current.clear();
    } else {
      current += character;
    }
  }
  if (!current.empty() || !result.empty()) {
    result.push_back(current);
  }
  return result;
}

std::string lastWord(const std::string& text) {
  size_t end = text.size();
  while (end > 0 && !std::isalnum(static_cast<unsigned char>(text[end - 1])) &&
         text[end - 1] != '_') {
    --end;
  }
  size_t begin = end;
  while (begin > 0 && (std::isalnum(static_cast<unsigned char>(text[begin - 1])) != 0 ||
                       text[begin - 1] == '_')) {
    --begin;
  }
  return text.substr(begin, end - begin);
}

// True when the parameter's type keyword is a combined sampler. The keyword must be the word
// right before the parameter name, so a name that merely contains it (mysampler2DIndex) is a
// parameter of another type.
bool isCombinedSamplerParam(const std::string& argument) {
  size_t typeEnd = argument.size();
  while (typeEnd > 0 && isIdentChar(argument[typeEnd - 1])) {
    --typeEnd;
  }
  while (typeEnd > 0 && isSpaceChar(argument[typeEnd - 1])) {
    --typeEnd;
  }
  size_t typeStart = typeEnd;
  while (typeStart > 0 && isIdentChar(argument[typeStart - 1])) {
    --typeStart;
  }
  const std::string type = argument.substr(typeStart, typeEnd - typeStart);
  return type == "sampler2D" || type == "CHAIN_LEAF_SAMPLER";
}

/// The head of one function definition: `type name(arguments) {`.
struct FunctionHead {
  size_t end = 0;
  std::string name = {};
  std::string arguments = {};
};

bool matchFunctionHead(const std::string& source, size_t start, FunctionHead* head) {
  size_t pos = start;
  if (pos >= source.size() || !isIdentChar(source[pos])) {
    return false;
  }
  while (pos < source.size() && isIdentChar(source[pos])) {
    ++pos;
  }
  // An array return type (`vec4[2] name(`) carries its size between the type and the name.
  const size_t bracket = skipSpaces(source, pos);
  if (bracket < source.size() && source[bracket] == '[') {
    const size_t close = source.find(']', bracket + 1);
    if (close == std::string::npos) {
      return false;
    }
    pos = close + 1;
  }
  const size_t afterSpaces = skipSpaces(source, pos);
  if (afterSpaces == pos) {
    return false;
  }
  pos = afterSpaces;
  if (pos >= source.size() || !isIdentChar(source[pos])) {
    return false;
  }
  const size_t nameStart = pos;
  while (pos < source.size() && isIdentChar(source[pos])) {
    ++pos;
  }
  const size_t nameEnd = pos;
  pos = skipSpaces(source, pos);
  if (pos >= source.size() || source[pos] != '(') {
    return false;
  }
  const size_t close = source.find(')', pos + 1);
  if (close == std::string::npos) {
    return false;
  }
  head->arguments = source.substr(pos + 1, close - pos - 1);
  pos = skipSpaces(source, close + 1);
  if (pos >= source.size() || source[pos] != '{') {
    return false;
  }
  head->name = source.substr(nameStart, nameEnd - nameStart);
  head->end = pos + 1;
  return true;
}

std::vector<SamplerParamFunction> collectSamplerParamFunctions(const std::string& source,
                                                               std::vector<SamplerScope>* scopes) {
  std::vector<SamplerParamFunction> functions = {};
  size_t position = 0;
  while (position < source.size()) {
    if (!isIdentChar(source[position])) {
      ++position;
      continue;
    }
    FunctionHead head = {};
    if (!matchFunctionHead(source, position, &head)) {
      ++position;
      continue;
    }
    // A parameter can shadow a uniform, and is only visible in its own function.
    scopes->push_back({head.end, scopes->front().names});
    auto& names = scopes->back().names;
    const auto arguments = splitArguments(head.arguments);
    // Collect overloads together so each call is expanded once at its original argument indices.
    auto function = std::find_if(functions.begin(), functions.end(),
                                 [&](const auto& f) { return f.funcName == head.name; });
    for (size_t index = 0; index < arguments.size(); ++index) {
      const std::string name = lastWord(arguments[index]);
      if (!isCombinedSamplerParam(arguments[index])) {
        names.erase(std::remove(names.begin(), names.end(), name), names.end());
        continue;
      }
      if (name.empty()) {
        continue;
      }
      if (function == functions.end()) {
        functions.push_back({head.name});
        function = functions.end() - 1;
      }
      function->samplerIndices.push_back(index);
      names.push_back(name);
    }
    // Only top-level declarations start a new sampler scope. In particular, "else if (...) {"
    // inside the body has the same token shape as a function head.
    position = head.end;
    size_t depth = 1;
    while (position < source.size() && depth > 0) {
      const char ch = source[position++];
      if (ch == '{') ++depth;
      if (ch == '}') --depth;
    }
  }
  return functions;
}

// The leftmost combined-sampler type keyword at or after `from`, or npos.
size_t findNextSamplerType(const std::string& source, size_t from) {
  const size_t sampler = source.find("sampler2D", from);
  const size_t chain = source.find("CHAIN_LEAF_SAMPLER", from);
  if (sampler == std::string::npos) {
    return chain;
  }
  if (chain == std::string::npos) {
    return sampler;
  }
  return std::min(sampler, chain);
}

// Splits every combined-sampler parameter (`sampler2D name,` or `sampler2D name)`) into a texture
// parameter followed by a sampler parameter.
std::string splitSamplerParamSignatures(const std::string& source, const std::string& suffix) {
  std::string result = {};
  result.reserve(source.size());
  size_t last = 0;
  size_t position = 0;
  while (position < source.size()) {
    const size_t hit = findNextSamplerType(source, position);
    if (hit == std::string::npos) {
      break;
    }
    const bool chain = matchesAt(source, hit, "CHAIN_LEAF_SAMPLER");
    size_t pos = hit + (chain ? 18 : 9);
    const size_t afterSpaces = skipSpaces(source, pos);
    if (afterSpaces == pos) {
      position = hit + 1;
      continue;
    }
    pos = afterSpaces;
    const size_t nameStart = pos;
    while (pos < source.size() && isIdentChar(source[pos])) {
      ++pos;
    }
    if (pos == nameStart) {
      position = hit + 1;
      continue;
    }
    const std::string name = source.substr(nameStart, pos - nameStart);
    const size_t separator = skipSpaces(source, pos);
    if (separator >= source.size() || (source[separator] != ',' && source[separator] != ')')) {
      position = hit + 1;
      continue;
    }
    result.append(source, last, hit - last);
    result += "texture2D " + name + ", sampler " + name + suffix;
    // The whitespace between the name and the separator belongs to the match; keep the separator.
    result.append(source, pos, separator + 1 - pos);
    last = position = separator + 1;
  }
  result.append(source, last, source.size() - last);
  return result;
}

// Expands the leading combined-sampler argument at call sites of sampler-param functions:
// "func(Tex, ..." becomes "func(Tex, Tex_Sampler, ...". The argument name must already refer to
// a known combined sampler (a top-level uniform or another sampler function parameter).
bool isSamplerIndex(const SamplerParamFunction& function, size_t index) {
  for (const auto samplerIndex : function.samplerIndices) {
    if (samplerIndex == index) {
      return true;
    }
  }
  return false;
}

bool isKnownName(const std::vector<std::string>& names, const std::string& name) {
  return std::find(names.begin(), names.end(), name) != names.end();
}

// Expands the combined-sampler argument at its own position in each call site: a known sampler
// name at a sampler parameter index gains the matching "_Sampler" argument right after it.
std::string expandSamplerCallArgs(const std::string& source,
                                  const std::vector<SamplerParamFunction>& functions,
                                  const std::vector<std::string>& combinedNames,
                                  const std::string& suffix) {
  auto result = source;
  for (const auto& function : functions) {
    const std::string call = function.funcName + "(";
    size_t offset = 0;
    while ((offset = result.find(call, offset)) != std::string::npos) {
      if (offset > 0 && isIdentChar(result[offset - 1])) {
        offset += call.size();
        continue;
      }
      const size_t open = offset + call.size() - 1;
      int depth = 0;
      size_t close = open;
      for (; close < result.size(); ++close) {
        if (result[close] == '(') {
          ++depth;
        } else if (result[close] == ')') {
          --depth;
          if (depth == 0) {
            break;
          }
        }
      }
      if (close >= result.size()) {
        break;
      }
      const auto arguments = splitArguments(result.substr(open + 1, close - open - 1));
      std::string rebuilt;
      for (size_t index = 0; index < arguments.size(); ++index) {
        if (index > 0) {
          rebuilt += ", ";
        }
        const std::string& argument = arguments[index];
        const size_t first = argument.find_first_not_of(" \t\r\n");
        const size_t last = argument.find_last_not_of(" \t\r\n");
        const std::string trimmed =
            first == std::string::npos ? "" : argument.substr(first, last - first + 1);
        if (isSamplerIndex(function, index) && isKnownName(combinedNames, trimmed)) {
          rebuilt += trimmed + ", " + trimmed + suffix;
        } else {
          rebuilt += argument;
        }
      }
      result.replace(open + 1, close - open - 1, rebuilt);
      offset = open + 1;
    }
  }
  return result;
}

std::string rewriteSamplerLayout(const std::string& source, bool preserveBindings) {
  // Use one suffix for uniforms, parameters and uses, including nested calls.
  std::string suffix = "_Sampler";
  while (source.find(suffix) != std::string::npos) {
    suffix += "0";
  }
  std::vector<SamplerScope> scopes = {{0, collectSamplerNames(source)}};
  const auto functions = collectSamplerParamFunctions(source, &scopes);
  std::string result;
  result.reserve(source.size());
  for (size_t i = 0; i < scopes.size(); ++i) {
    const auto& scope = scopes[i];
    const auto end = i + 1 < scopes.size() ? scopes[i + 1].start : source.size();
    auto text = source.substr(scope.start, end - scope.start);
    text = rewriteTextureLookups(text, scope.names, suffix);
    result += expandSamplerCallArgs(text, functions, scope.names, suffix);
  }
  result = splitSamplerParamSignatures(result, suffix);
  return replaceSamplerDecls(result, preserveBindings, suffix);
}

}  // namespace

std::string RewriteSamplerLayoutForWGSL(const std::string& source, bool preserveBindings) {
  return rewriteSamplerLayout(source, preserveBindings);
}

#endif  // TGFX_SHADER_TOOL_HAS_TINT

}  // namespace tgfx
