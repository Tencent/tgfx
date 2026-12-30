///////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
///////////////////////////////////////////////////////////////////////////////////////////////

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "gpu/ShaderDump.h"
#include "gtest/gtest.h"

#if TGFX_SHADER_DUMP
#include "../shader_tool/ScratchDir.h"
#include "gpu/ir/ProgramIR.h"

namespace tgfx {
namespace {

// One switch, one directory: each case names its own root and restores both switches when it
// ends, so the cases never see each other's files.
class ShaderDumpTest : public testing::Test {
 protected:
  void TearDown() override {
    SetSwitch("TGFX_DUMP_SHADERS", nullptr);
    SetSwitch("TGFX_DUMP_IR_DIR", nullptr);
    ShaderDump::SetContext("runtime");
  }

  static void SetSwitch(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value != nullptr ? value : "");
#else
    if (value != nullptr) {
      setenv(name, value, 1);
    } else {
      unsetenv(name);
    }
#endif
  }

  std::string RootPath() const {
    return root.string();
  }

  std::vector<std::filesystem::path> FilesUnder(const std::filesystem::path& directory) const {
    std::vector<std::filesystem::path> files = {};
    std::error_code error = {};
    if (!std::filesystem::exists(directory, error)) {
      return files;
    }
    for (const auto& entry : std::filesystem::recursive_directory_iterator(directory, error)) {
      if (entry.is_regular_file()) {
        files.push_back(entry.path());
      }
    }
    return files;
  }

  static std::string ReadFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  }

  ScratchDir scratch{"dump"};
  const std::filesystem::path root = std::filesystem::path(scratch.dir()) / "output";
};

TEST_F(ShaderDumpTest, WritesAShaderUnderTheReadablePath) {
  SetSwitch("TGFX_DUMP_SHADERS", RootPath().c_str());
  ShaderDump::SetContext("CanvasTest.Clip");
  DumpIdentity identity = {};
  identity.programKey = "8:0000002a0000000b";
  identity.processors = {"GaussianBlur2DFragmentProcessor", "ComposeFragmentProcessor"};
  identity.dumpIndex = 7;
  const std::string text = "void main() {}\n";
  ShaderDump::DumpShader(identity, "opengl", ShaderStage::Fragment, "glsl", text.data(),
                         text.size(), true);

  const auto files = FilesUnder(root / "opengl" / "CanvasTest.Clip");
  ASSERT_EQ(files.size(), 1u);
  // <summary>_<hash8>_<stage>.<ext>: the chain reads at a glance, the hash pairs it with its IR.
  const std::string name = files.front().filename().string();
  EXPECT_NE(name.find("GaussianBlur2D-Compose_"), std::string::npos) << name;
  EXPECT_NE(name.find("_frag.glsl"), std::string::npos) << name;
  const std::string content = ReadFile(files.front());
  EXPECT_NE(content.find("// tgfx shader dump"), std::string::npos);
  EXPECT_NE(content.find("// program: 8:0000002a0000000b"), std::string::npos);
  EXPECT_NE(content.find("// label: CanvasTest.Clip"), std::string::npos);
  EXPECT_NE(content.find("// dumpIndex: 7"), std::string::npos);
  EXPECT_NE(content.find("GaussianBlur2DFragmentProcessor > ComposeFragmentProcessor"),
            std::string::npos);
  // The header is comments, so the payload stays a shader the driver can still compile.
  EXPECT_NE(content.find(text), std::string::npos);
}

TEST_F(ShaderDumpTest, OperatorNotesOnlyAppearInTheFragmentDump) {
  SetSwitch("TGFX_DUMP_SHADERS", RootPath().c_str());
  ProgramIR ir = {};
  auto& call = ir.fragment.nodes.emplace_back();
  call.kind = IRNodeKind::Call;
  call.aux = static_cast<uint32_t>(OperatorID::TextureGrainFBM);
  ir.fragment.calls.push_back(0);
  DumpIdentity identity = {};
  ShaderDump::DumpProgram(&identity, ir);
  DumpIdentityScope scope(&identity);
  ShaderModuleDescriptor module = {};
  module.code = "void main() {}";
  for (auto stage : {ShaderStage::Vertex, ShaderStage::Fragment}) {
    module.stage = stage;
    DumpShaderModule(module);
    EXPECT_EQ(module.code, "void main() {}");
  }
  const auto files = FilesUnder(root);
  ASSERT_EQ(files.size(), 2u);
  for (const auto& path : files) {
    EXPECT_EQ(ReadFile(path).find("fn/noise/grain.glsl") != std::string::npos,
              path.filename().string().find("_frag.") != std::string::npos);
  }
}

TEST_F(ShaderDumpTest, ModuleDumpUsesOnlyTheDeclaredPayload) {
  SetSwitch("TGFX_DUMP_SHADERS", RootPath().c_str());
  ShaderModuleDescriptor descriptor = {};
  descriptor.code = "void main() {}";
  descriptor.binaryData = {'A', 0, 'B'};
  descriptor.format = ShaderCodeFormat::HLSL;
  DumpShaderModule(descriptor);
  descriptor.format = ShaderCodeFormat::DXBC;
  DumpShaderModule(descriptor);
  const auto files = FilesUnder(root);
  ASSERT_EQ(files.size(), 2u);
  for (const auto& path : files) {
    if (path.extension() == ".hlsl") {
      EXPECT_NE(ReadFile(path).find(descriptor.code), std::string::npos);
    } else {
      EXPECT_EQ(path.extension(), ".dxbc");
      EXPECT_EQ(ReadFile(path), std::string("A\0B", 3));
    }
  }
  descriptor.binaryData.clear();
  DumpShaderModule(descriptor);
  EXPECT_EQ(FilesUnder(root).size(), 2u);
}

TEST_F(ShaderDumpTest, BorrowedSpirvKeepsTheModuleBytesAndIdentity) {
  SetSwitch("TGFX_DUMP_SHADERS", RootPath().c_str());
  DumpIdentity identity = {};
  identity.processors = {"TestProcessor"};
  ShaderDump::SetContext("runtime");
  identity.operatorNotes = "// source notes";
  DumpIdentityScope scope(&identity);
  const uint32_t words[] = {0x07230203u, 0x00010000u, 0, 1, 0};
  const auto* bytes = reinterpret_cast<const char*>(words);
  DumpShaderModule(ShaderCodeFormat::SPIRV, ShaderStage::Fragment, {{bytes, sizeof(words)}, false});
  const auto files = FilesUnder(root / "vulkan" / "runtime");
  ASSERT_EQ(files.size(), 1u);
  EXPECT_EQ(files.front().filename().string().find("Test_"), 0u);
  EXPECT_NE(files.front().filename().string().find("_frag.spv"), std::string::npos);
  EXPECT_EQ(ReadFile(files.front()), std::string(bytes, sizeof(words)));
}

TEST_F(ShaderDumpTest, KeepsTheLabelInsideTheDumpDirectory) {
  SetSwitch("TGFX_DUMP_SHADERS", RootPath().c_str());
  ShaderDump::SetContext("../../etc/passwd");
  const std::string text = "void main() {}\n";
  ShaderDump::DumpShader({}, "opengl", ShaderStage::Fragment, "glsl", text.data(), text.size(),
                         true);

  // The label cannot walk out of the root: every file the dump wrote is still under it.
  ASSERT_FALSE(FilesUnder(root).empty());
  const auto parent = root.parent_path();
  EXPECT_FALSE(std::filesystem::exists(parent / "etc" / "passwd"));
  EXPECT_FALSE(std::filesystem::exists(root / ".." / "etc" / "passwd"));
}

TEST_F(ShaderDumpTest, WritesTheIRWithoutABackendDirectory) {
  SetSwitch("TGFX_DUMP_IR_DIR", RootPath().c_str());
  ShaderDump::SetContext("LayerTest.GlassStyle");
  DumpIdentity identity = {};
  identity.processors = {"GlassRefractionFragmentProcessor"};
  ShaderDump::DumpIR(identity, "values:\n");

  const auto files = FilesUnder(root / "LayerTest.GlassStyle");
  ASSERT_EQ(files.size(), 1u);
  const std::string name = files.front().filename().string();
  EXPECT_NE(name.find("GlassRefraction_"), std::string::npos) << name;
  EXPECT_NE(name.find(".ir.txt"), std::string::npos) << name;
  EXPECT_NE(ReadFile(files.front()).find("values:"), std::string::npos);
}

TEST_F(ShaderDumpTest, ProgramDumpRequiresAnIdentityAndAnIRDirectory) {
  ProgramIR ir = {};
  DumpIdentity identity = {};
  SetSwitch("TGFX_DUMP_IR_DIR", nullptr);
  SetSwitch("TGFX_DUMP_SHADERS", RootPath().c_str());
  ShaderDump::DumpProgram(&identity, ir);
  EXPECT_TRUE(FilesUnder(root).empty());

  SetSwitch("TGFX_DUMP_IR_DIR", RootPath().c_str());
  ShaderDump::DumpProgram(nullptr, ir);
  EXPECT_TRUE(FilesUnder(root).empty());
  ShaderDump::DumpProgram(&identity, ir);
  EXPECT_EQ(FilesUnder(root).size(), 1u);
}

TEST_F(ShaderDumpTest, LeavesAnUnchangedPayloadAlone) {
  SetSwitch("TGFX_DUMP_SHADERS", RootPath().c_str());
  const std::string text = "void main() {}\n";
  ShaderDump::DumpShader({}, "opengl", ShaderStage::Fragment, "glsl", text.data(), text.size(),
                         true);
  const auto files = FilesUnder(root);
  ASSERT_EQ(files.size(), 1u);
  const auto firstWrite = std::filesystem::last_write_time(files.front());
  ShaderDump::DumpShader({}, "opengl", ShaderStage::Fragment, "glsl", text.data(), text.size(),
                         true);
  // A rebuild of the same program writes the same name and the same bytes, so a diff loop
  // watching the directory sees nothing move.
  EXPECT_EQ(std::filesystem::last_write_time(files.front()), firstWrite);
  EXPECT_EQ(FilesUnder(root).size(), 1u);
}

TEST_F(ShaderDumpTest, StaysQuietWithoutASwitch) {
  const int filesBefore = ShaderDump::FileCount();
  ShaderDump::SetContext("CanvasTest.Clip");
  const std::string text = "void main() {}\n";
  ShaderDump::DumpShader({}, "opengl", ShaderStage::Fragment, "glsl", text.data(), text.size(),
                         true);
  ShaderDump::DumpIR({}, "values:\n");
  // Neither switch names a directory, so the dump creates nothing and counts nothing.
  EXPECT_FALSE(std::filesystem::exists(root));
  EXPECT_EQ(ShaderDump::FileCount(), filesBefore);
}

}  // namespace
}  // namespace tgfx

#endif  // TGFX_SHADER_DUMP
