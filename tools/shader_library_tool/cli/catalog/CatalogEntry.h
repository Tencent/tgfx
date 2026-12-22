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

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tgfx {

struct SourceToken {
  std::string text;
  size_t line;
  bool identifier;
  size_t offset;
};

/// One parameter of a parsed signature. The parser only reads the spelling: the base type with
/// the precision and direction qualifiers and the array suffix removed, the name, the array length
/// and whether the parameter is written back.
struct ParsedParam {
  std::string type = {};
  /// Link symbol used by every target.
  std::string name = {};
  uint32_t arrayCount = 0;
  bool uniform = false;
  bool isOutput = false;
};

struct ParsedSignature {
  std::string returnType = {};
  std::vector<ParsedParam> params = {};
};

/// One annotated function of the shader catalog: its own text, the file it came from and the
/// dependencies the body calls.
struct CatalogEntry {
  /// Link symbol used by every target.
  std::string name = {};
  /// The file's path relative to the shader directory — the manifest's module source.
  std::string path = {};
  ParsedSignature signature = {};
  std::vector<SourceToken> tokens = {};
  size_t nameToken = 0;
  size_t bodyStart = 0;
  std::string source = {};
  // Edges index the name-sorted catalog. order is the dependency-first module position.
  std::vector<size_t> dependencies;
  std::vector<std::pair<size_t, size_t>> calls;  // token and resolved target
  size_t lastSensitive = 0;
  size_t order = 0;
  enum Stage : unsigned { Vertex = 1, Fragment = 2 };
  unsigned stages = 0;
  bool requiresUniformExecution = false;
  bool resultMayVary = false;
  enum class Visibility { Private, Export, Operator };
  Visibility visibility = Visibility::Private;
  const std::string& sourceName() const {
    return tokens[nameToken].text;
  }
  /// The one-based line the `//@op` annotation sits on; zero when the file declares no operator.
  size_t opLine = 0;
  /// The stage the annotation declares ("vertex" or "fragment").
  std::string opStage = {};
};

}  // namespace tgfx
