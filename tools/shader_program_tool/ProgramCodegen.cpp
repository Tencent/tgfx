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

#include <sstream>
#include "Program.h"

namespace tgfx {
namespace {
// std140 permits a scalar in the fourth lane of a vec3. Only array elements and matrix
// columns have a 16-byte stride. Preserve the reflected byte offsets even for explicit gaps.
void WritePadding(std::ostream& out, size_t cursor, size_t end) {
  if (cursor < end) {
    out << "  std::uint8_t tgfxPadding" << cursor << "[" << end - cursor << "];\n";
  }
}

void Structure(std::ostream& out, const UniformLayout& layout) {
  size_t cursor = 0;
  out << "struct alignas(16) " << layout.name << " {\n";
  for (const auto& field : layout.fields) {
    WritePadding(out, cursor, field.offset);
    // A previous field can hide the nested type's name in C++.
    out << (field.nested ? "  struct " : "  ") << field.type << " " << field.name;
    if (field.count) out << "[" << field.count << "]";
    if (field.columns > 1) out << "[" << field.columns << "]";
    auto lanes = !field.nested && (field.count || field.columns > 1) ? 4 : field.rows;
    if (lanes > 1) out << "[" << lanes << "]";
    out << ";";
    if (lanes != field.rows) out << "  // " << field.rows << " value(s) per 16-byte stride";
    out << "\n";
    cursor = field.offset + field.size;
  }
  WritePadding(out, cursor, layout.size);
  out << "};\nstatic_assert(sizeof(" << layout.name << ") == " << layout.size << ");\n";
  for (const auto& field : layout.fields) {
    out << "static_assert(offsetof(" << layout.name << ", " << field.name << ") == " << field.offset
        << ");\n";
  }
  out << "\n";
}

void Constants(std::ostream& out, const char* name, const std::vector<Binding>& bindings) {
  if (bindings.empty()) return;
  out << "namespace " << name << " {\n";
  for (size_t i = 0; i < bindings.size(); ++i)
    out << "inline constexpr unsigned " << bindings[i].name << " = " << i << ";\n";
  out << "}  // namespace " << name << "\n\n";
}

void Layout(std::ostream& out, const char* field, const char* names,
            const std::vector<Binding>& bindings) {
  for (auto& b : bindings) {
    auto visibility = b.slots[0] < 0 ? "Fragment" : (b.slots[1] < 0 ? "Vertex" : "VertexFragment");
    out << "  layout." << field << ".emplace_back(\"" << b.name << "\", " << names << "::" << b.name
        << ", tgfx::ShaderVisibility::" << visibility << ");\n";
  }
}

void Text(std::ostream& out, const char* format, const std::array<std::string, 2>& pair,
          const std::string& indent = "      ") {
  out << indent << "vs.format = fs.format = tgfx::ShaderCodeFormat::" << format << ";\n";
  for (size_t i = 0; i < 2; ++i) {
    // Split long literals to stay below MSVC's per-literal limit.
    out << indent << (i == 0 ? "vs" : "fs") << ".code = ";
    const auto& source = pair[i];
    std::string delimiter = "tgfx";
    while (source.find(")" + delimiter + "\"") != std::string::npos) delimiter += "x";
    for (size_t pos = 0; pos < source.size(); pos += 12000)
      out << "R\"" << delimiter << "(" << source.substr(pos, 12000) << ")" << delimiter << "\"";
    out << ";\n";
  }
}

template <typename T>
void Binary(std::ostream& out, const char* module, const std::vector<T>& words) {
  out << "      {\n        static const std::" << (sizeof(T) == 4 ? "uint32_t" : "uint8_t")
      << " words[] = {";
  for (size_t i = 0; i < words.size(); ++i) {
    if (i % 8 == 0) out << "\n          ";
    out << "0x" << std::hex << static_cast<uint32_t>(words[i]) << std::dec << "u, ";
  }
  out << "\n        };\n        const auto* bytes = reinterpret_cast<const std::uint8_t*>(words);\n"
      << "        " << module << ".binaryData.assign(bytes, bytes + sizeof(words));\n      }\n";
}

void WriteLimitCheck(std::ostream& out, const std::string& name, const char* field,
                     uint32_t required) {
  if (!required) return;
  out << "        if (caps->" << field << " && caps->" << field << " < " << required << "u) {\n"
      << "          tgfx::PrintError(\"" << name << ": " << field << " requires " << required
      << ", device limit %u.\", caps->" << field << ");\n"
      << "          return false;\n        }\n";
}
}  // namespace

std::string GenerateHeader(const std::string& name, const Program& program) {
  std::ostringstream out;
  out << "#pragma once\n\n#include <cstddef>\n#include <cstdint>\n#include \"tgfx/gpu/GPU.h\"\n\n"
      << "namespace " << name << " {\n\n";
  for (const auto& layout : program.layouts) Structure(out, layout);
  Constants(out, "Uniforms", program.blocks);
  Constants(out, "Textures", program.textures);
  out << "// Installs only the two shader modules, entry points and resource layout.\n"
      << "bool Setup(tgfx::GPU* gpu, tgfx::RenderPipelineDescriptor* out);\n\n"
      << "}  // namespace " << name << "\n";
  return out.str();
}

std::string GenerateSource(const std::string& name, const Program& program) {
  std::ostringstream out;
  out << "#include \"" << name
      << ".h\"\n#include <utility>\n#include \"tgfx/platform/Print.h\"\n\nnamespace " << name
      << " {\n\n";
  out << R"(bool Setup(tgfx::GPU* gpu, tgfx::RenderPipelineDescriptor* out) {
  if (!gpu || !out || !gpu->info()) return false;
  tgfx::ShaderModuleDescriptor vs = {}, fs = {};
  vs.stage = tgfx::ShaderStage::Vertex;
  fs.stage = tgfx::ShaderStage::Fragment;
  const char* entry = "main";
  switch (gpu->info()->backend) {
)";
  if (!program.glsl[0].empty() || !program.gles[0].empty()) {
    out << R"(    case tgfx::Backend::OpenGL: {
      vs.glFlipFrontFace = true;
      const auto& version = gpu->info()->version;
      if (version.find("OpenGL ES") != std::string::npos ||
          version.find("WebGL") != std::string::npos) {
)";
    if (program.gles[0].empty()) out << "        return false;\n";
    else
      Text(out, "GLSL", program.gles, "        ");
    out << "      } else {\n";
    if (program.glsl[0].empty()) out << "        return false;\n";
    else {
      Text(out, "GLSL", program.glsl, "        ");
      for (const auto& [location, input] : program.glAttributeNames) {
        out << "        vs.glAttributeNames.emplace(" << location << "u, \"" << input << "\");\n";
      }
    }
    out << "      }\n      break;\n    }\n";
  }
  if (!program.metal[0].empty()) {
    out << "    case tgfx::Backend::Metal:\n      entry = \"main0\";\n";
    out << "      fs.sampleMaskOutput = true;\n";
    if (program.metallib[0].empty()) Text(out, "MSL", program.metal);
    else {
      out << "      vs.format = fs.format = tgfx::ShaderCodeFormat::METALLIB;\n";
      Binary(out, "vs", program.metallib[0]);
      Binary(out, "fs", program.metallib[1]);
    }
    out << "      break;\n";
  }
  if (!program.spirv[0].empty()) {
    out << "    case tgfx::Backend::Vulkan:\n      vs.format = fs.format = "
           "tgfx::ShaderCodeFormat::SPIRV;\n";
    Binary(out, "vs", program.spirv[0]);
    Binary(out, "fs", program.spirv[1]);
    out << "      break;\n";
  }
  if (!program.hlsl[0].empty()) {
    out << "    case tgfx::Backend::D3D12:\n";
    if (program.dxbc[0].empty()) Text(out, "HLSL", program.hlsl);
    else {
      out << "      vs.format = fs.format = tgfx::ShaderCodeFormat::DXBC;\n";
      Binary(out, "vs", program.dxbc[0]);
      Binary(out, "fs", program.dxbc[1]);
    }
    out << "      break;\n";
  }
  if (!program.wgsl[0].empty()) {
    out << "    case tgfx::Backend::WebGPU:\n";
    if (program.vertexLocations || program.varyingLocations) {
      out << "      if (const auto* caps = gpu->limits()) {\n";
      WriteLimitCheck(out, name, "maxVertexAttributes", program.vertexLocations);
      WriteLimitCheck(out, name, "maxInterStageLocations", program.varyingLocations);
      out << "      }\n";
    }
    Text(out, "WGSL", program.wgsl);
    out << "      break;\n";
  }
  out << "    default:\n      return false;\n  }\n";
  if (!program.blocks.empty()) {
    out << "  if (vs.format != tgfx::ShaderCodeFormat::GLSL) {\n";
    for (auto& b : program.blocks) {
      for (size_t i = 0; i < 2; ++i)
        if (b.slots[i] >= 0)
          out << "    " << (i == 0 ? "vs" : "fs") << ".uniformSlots.emplace(\"" << b.name << "\", "
              << b.slots[i] << ");\n";
    }
    out << "  }\n";
  }
  out << R"(  auto vertex = gpu->createShaderModule(vs);
  if (!vertex) return false;
  auto fragment = gpu->createShaderModule(fs);
  if (!fragment) return false;
  tgfx::BindingLayout layout = {};
)";
  Layout(out, "uniformBlocks", "Uniforms", program.blocks);
  Layout(out, "textureSamplers", "Textures", program.textures);
  out << R"(  out->vertex.module = std::move(vertex);
  out->fragment.module = std::move(fragment);
  out->vertex.entryPoint = entry;
  out->fragment.entryPoint = entry;
  out->layout = std::move(layout);
  return true;
}

}  // namespace )"
      << name << "\n";
  return out.str();
}
}  // namespace tgfx
