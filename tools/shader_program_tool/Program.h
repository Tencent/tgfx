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
//  Unless required by applicable law or agreed to in writing, software distributed under
//  the license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. see the license for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace tgfx {
struct ProgramOptions {
  std::string name;
  std::array<std::string, 2> paths = {};
  std::string defines;
  std::string metalSDK;
  std::string minOS;
  bool dxbc = false;
  std::set<std::string> targets;
};

struct Binding {
  std::string name;
  // The index in the program's binding list is the public slot. The corresponding
  // backend slots are stage-local, and -1 denotes a stage that does not use this binding.
  std::array<int, 2> slots = {-1, -1};
  bool relaxedSamplerPrecision = false;
};

struct UniformField {
  std::string type, name;
  size_t offset = 0, size = 0;
  uint32_t rows = 1, columns = 1, count = 0;
  bool nested = false;
  bool relaxedPrecision = false;

  bool operator==(const UniformField& other) const {
    return std::tie(type, name, offset, size, rows, columns, count, nested, relaxedPrecision) ==
           std::tie(other.type, other.name, other.offset, other.size, other.rows, other.columns,
                    other.count, other.nested, other.relaxedPrecision);
  }
};

struct UniformLayout {
  std::string name;
  size_t size = 0;
  std::vector<UniformField> fields;
};

struct Program {
  std::map<uint32_t, std::string> glAttributeNames;
  uint32_t vertexLocations = 0;
  uint32_t varyingLocations = 0;
  std::vector<UniformLayout> layouts;
  std::vector<Binding> blocks;
  std::vector<Binding> textures;
  std::array<std::string, 2> glsl, gles, metal, hlsl, wgsl;
  std::array<std::vector<uint8_t>, 2> metallib, dxbc;
  std::array<std::vector<uint32_t>, 2> spirv;
};

bool IsIdentifier(const std::string& name);
bool CompileProgram(const ProgramOptions& options, Program* program, std::string* error);
bool CompileNative(const ProgramOptions& options, Program* program, std::string* error);
std::string GenerateHeader(const std::string& name, const Program& program);
std::string GenerateSource(const std::string& name, const Program& program);
}  // namespace tgfx
