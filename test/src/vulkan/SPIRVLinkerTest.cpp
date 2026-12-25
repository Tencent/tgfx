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

#include <algorithm>
#include <string>
#include <vector>
#include "gpu/spirv/SPIRVLinker.h"
#include "gpu/spirv/SPIRVWriter.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {

constexpr uint16_t OP_FUNCTION = 54;
constexpr uint16_t OP_FUNCTION_END = 56;
constexpr uint16_t OP_FUNCTION_CALL = 57;
constexpr uint16_t OP_LABEL = 248;
constexpr uint16_t OP_CAPABILITY = 17;
constexpr uint16_t OP_ENTRY_POINT = 15;
constexpr uint16_t OP_EXT_INST_IMPORT = 11;
constexpr uint16_t OP_TYPE_FLOAT = 22;
constexpr uint16_t OP_TYPE_POINTER = 32;
constexpr uint16_t OP_DECORATE = 71;
constexpr uint32_t CAPABILITY_LINKAGE = 5;
constexpr uint32_t DECORATION_LINKAGE_ATTRIBUTES = 41;

void Append(std::vector<uint32_t>* words, uint16_t opcode, const std::vector<uint32_t>& operands) {
  words->push_back((static_cast<uint32_t>(operands.size() + 1) << 16) | opcode);
  words->insert(words->end(), operands.begin(), operands.end());
}

/// The operands of an instruction that carries a name: a head, the name's words, then a tail.
std::vector<uint32_t> WithName(const std::vector<uint32_t>& head, const char* name,
                               const std::vector<uint32_t>& tail) {
  std::vector<uint32_t> operands = head;
  const auto words = spirv::NameWords(name);
  operands.insert(operands.end(), words.begin(), words.end());
  operands.insert(operands.end(), tail.begin(), tail.end());
  return operands;
}

std::vector<uint32_t> Module(uint32_t bound) {
  return {0x07230203u, 0x00010000u, 0u, bound, 0u};
}

/// A frame that imports "op": a fragment entry point, an output variable, the import declaration
/// and one call whose argument is staged in a local, the shape the shader builder emits.
std::vector<uint32_t> Frame(bool withNames = false) {
  auto words = Module(20);
  Append(&words, 17, {1});                            // OpCapability Shader
  Append(&words, 14, {0, 1});                         // OpMemoryModel
  Append(&words, 15, WithName({4, 1}, "main", {6}));  // OpEntryPoint Fragment main %6
  Append(&words, 16, {1, 7});                         // OpExecutionMode OriginUpperLeft
  if (withNames) {
    Append(&words, 5, WithName({1}, "main", {}));
    Append(&words, 5, WithName({10}, "stub", {}));
    Append(&words, 5, WithName({11}, "argument", {}));
    Append(&words, 71, {11, 0});  // RelaxedPrecision
  }
  Append(&words, 71, {6, 30, 0});                     // OpDecorate %6 Location 0
  Append(&words, 19, {2});                            // OpTypeVoid %2
  Append(&words, 22, {3, 32});                        // OpTypeFloat %3
  Append(&words, 23, {4, 3, 4});                      // OpTypeVector %4
  Append(&words, 32, {5, 3, 4});                      // OpTypePointer Output %4
  Append(&words, 33, {7, 2});                         // OpTypeFunction void()
  Append(&words, 32, {9, 7, 3});                      // OpTypePointer Function %3
  Append(&words, 33, {8, 4, 9});                      // OpTypeFunction %4(%9)
  Append(&words, 59, {5, 6, 3});                      // OpVariable Output %6
  Append(&words, 43, {3, 14, 0x3F800000u});           // OpConstant %3 %14 1.0
  Append(&words, 54, {4, 10, 0, 8});                  // OpFunction %10 (the import)
  Append(&words, 55, {9, 11});                        // OpFunctionParameter %11
  Append(&words, 56, {});                             // OpFunctionEnd
  Append(&words, 71, WithName({10, 41}, "op", {1}));  // LinkageAttributes Import
  Append(&words, 54, {2, 1, 0, 7});                   // OpFunction main
  Append(&words, 248, {12});                          // OpLabel
  Append(&words, 59, {9, 13, 7});                     // OpVariable Function %13
  Append(&words, 62, {13, 14});                       // OpStore
  Append(&words, 57, {4, 15, 10, 13});                // OpFunctionCall %15 = %10(%13)
  Append(&words, 62, {6, 15});                        // OpStore output
  Append(&words, 253, {});                            // OpReturn
  Append(&words, 56, {});                             // OpFunctionEnd
  return words;
}

/// The module that exports `exportName`: the same signature, its own types and a body that widens
/// the loaded parameter into a vec4. `importName` is the extended instruction set it imports.
std::vector<uint32_t> LibraryNamed(const char* exportName,
                                   const char* importName = "GLSL.std.450") {
  auto words = Module(20);
  Append(&words, 17, {1});                                 // OpCapability Shader
  Append(&words, 17, {5});                                 // OpCapability Linkage
  Append(&words, 14, {0, 1});                              // OpMemoryModel
  Append(&words, 11, WithName({1}, importName, {}));       // OpExtInstImport
  Append(&words, 71, WithName({6, 41}, exportName, {0}));  // LinkageAttributes Export
  Append(&words, 22, {2, 32});                             // OpTypeFloat %2
  Append(&words, 23, {3, 2, 4});                           // OpTypeVector %3
  Append(&words, 32, {4, 7, 2});                           // OpTypePointer Function %2
  Append(&words, 33, {5, 3, 4});                           // OpTypeFunction %3(%4)
  Append(&words, 46, {2, 11});                             // OpConstantNull %2 %11
  Append(&words, 54, {3, 6, 0, 5});                        // OpFunction %6
  Append(&words, 55, {4, 7});                              // OpFunctionParameter %7
  Append(&words, 248, {8});                                // OpLabel
  Append(&words, 61, {2, 9, 7});                           // OpLoad %9 = %7
  Append(&words, 80, {3, 10, 9, 9, 9, 9});                 // OpCompositeConstruct
  Append(&words, 254, {10});                               // OpReturnValue
  Append(&words, 56, {});                                  // OpFunctionEnd
  return words;
}

std::vector<uint32_t> Library() {
  return LibraryNamed("op");
}

size_t CountOpcode(const std::vector<uint32_t>& words, uint16_t opcode) {
  size_t count = 0;
  for (size_t offset = 5; offset < words.size();) {
    const auto header = words[offset];
    const auto wordCount = header >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((header & 0xFFFFu) == opcode) {
      ++count;
    }
    offset += wordCount;
  }
  return count;
}

bool HasDecoration(const std::vector<uint32_t>& words, uint32_t decoration) {
  for (size_t offset = 5; offset < words.size();) {
    const auto header = words[offset];
    const auto wordCount = header >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((header & 0xFFFFu) == OP_DECORATE && wordCount > 2 && words[offset + 2] == decoration) {
      return true;
    }
    offset += wordCount;
  }
  return false;
}

/// The function the first call names, or zero when the module carries no call.
uint32_t CallCallee(const std::vector<uint32_t>& words) {
  for (size_t offset = 5; offset < words.size();) {
    const auto header = words[offset];
    const auto wordCount = header >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((header & 0xFFFFu) == OP_FUNCTION_CALL) {
      return words[offset + 3];
    }
    offset += wordCount;
  }
  return 0;
}

/// The functions of a module, split by whether they carry a body: an import declaration has none.
struct Functions {
  std::vector<uint32_t> withBody = {};
  std::vector<uint32_t> withoutBody = {};
};

Functions CollectFunctions(const std::vector<uint32_t>& words) {
  Functions functions = {};
  for (size_t offset = 5; offset < words.size();) {
    const auto header = words[offset];
    const auto wordCount = header >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((header & 0xFFFFu) != OP_FUNCTION) {
      offset += wordCount;
      continue;
    }
    const auto id = words[offset + 2];
    bool hasBody = false;
    auto inner = offset + wordCount;
    while (inner < words.size()) {
      const auto innerHeader = words[inner];
      const auto innerCount = innerHeader >> 16;
      if (innerCount == 0) {
        break;
      }
      if ((innerHeader & 0xFFFFu) == OP_LABEL) {
        hasBody = true;
      }
      inner += innerCount;
      if ((innerHeader & 0xFFFFu) == OP_FUNCTION_END) {
        break;
      }
    }
    (hasBody ? functions.withBody : functions.withoutBody).push_back(id);
    offset = inner;
  }
  return functions;
}

SPIRVModuleView ViewOf(const std::vector<uint32_t>& words) {
  return {words.data(), words.size()};
}

}  // namespace

TEST(SPIRVLinkerTest, ReplacesTheImportWithTheExportedFunction) {
  auto frame = Frame();
  auto library = Library();
  std::vector<uint32_t> linked = {};
  std::string error = {};
  ASSERT_TRUE(LinkSPIRVModules(ViewOf(frame), {ViewOf(library)}, &linked, &error)) << error;

  const auto functions = CollectFunctions(linked);
  EXPECT_EQ(functions.withBody.size(), 2u);    // main and the exported body
  EXPECT_TRUE(functions.withoutBody.empty());  // the import declaration is gone
  EXPECT_EQ(CountOpcode(linked, OP_FUNCTION_CALL), 1u);
  const auto callee = CallCallee(linked);
  EXPECT_NE(callee, 0u);
  EXPECT_NE(std::find(functions.withBody.begin(), functions.withBody.end(), callee),
            functions.withBody.end());
  EXPECT_EQ(CountOpcode(linked, OP_ENTRY_POINT), 1u);
}

TEST(SPIRVLinkerTest, DropsMetadataOnlyForRemovedImportIds) {
  auto frame = Frame(true);
  auto library = Library();
  std::vector<uint32_t> linked;
  std::string error;
  ASSERT_TRUE(LinkSPIRVModules(ViewOf(frame), {ViewOf(library)}, &linked, &error)) << error;
  EXPECT_EQ(CountOpcode(linked, 5), 1u);
  EXPECT_FALSE(HasDecoration(linked, 0));
  EXPECT_TRUE(HasDecoration(linked, 30));  // Location
}

TEST(SPIRVLinkerTest, DropsEveryLinkageTrace) {
  auto frame = Frame();
  auto library = Library();
  std::vector<uint32_t> linked = {};
  std::string error = {};
  ASSERT_TRUE(LinkSPIRVModules(ViewOf(frame), {ViewOf(library)}, &linked, &error)) << error;

  EXPECT_FALSE(HasDecoration(linked, DECORATION_LINKAGE_ATTRIBUTES));
  EXPECT_EQ(CountOpcode(linked, OP_CAPABILITY), 1u);  // Shader alone: Linkage is gone
  for (size_t offset = 5; offset < linked.size();) {
    const auto header = linked[offset];
    const auto wordCount = header >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((header & 0xFFFFu) == OP_CAPABILITY) {
      EXPECT_NE(linked[offset + 1], CAPABILITY_LINKAGE);
    }
    offset += wordCount;
  }
}

TEST(SPIRVLinkerTest, SharesTheTypesBothModulesDeclare) {
  auto frame = Frame();
  auto library = Library();
  std::vector<uint32_t> linked = {};
  std::string error = {};
  ASSERT_TRUE(LinkSPIRVModules(ViewOf(frame), {ViewOf(library)}, &linked, &error)) << error;

  EXPECT_EQ(CountOpcode(linked, OP_TYPE_FLOAT), 1u);    // both modules declared one float
  EXPECT_EQ(CountOpcode(linked, OP_TYPE_POINTER), 2u);  // output and function pointers, shared
}

TEST(SPIRVLinkerTest, RejectsAnImportNoModuleExports) {
  auto frame = Frame();
  std::vector<uint32_t> linked = {};
  std::string error = {};
  EXPECT_FALSE(LinkSPIRVModules(ViewOf(frame), {}, &linked, &error));
  EXPECT_NE(error.find("no module exports"), std::string::npos) << error;
}

TEST(SPIRVLinkerTest, RejectsASignatureTheExportDoesNotMatch) {
  auto frame = Frame();
  auto library = Library();
  // The export takes a vec4 where the import takes a Function-storage pointer.
  for (size_t offset = 5; offset < library.size();) {
    const auto header = library[offset];
    const auto wordCount = header >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((header & 0xFFFFu) == 33) {  // OpTypeFunction: ret, then the parameter types
      library[offset + 3] = 3;
    }
    offset += wordCount;
  }
  std::vector<uint32_t> linked = {};
  std::string error = {};
  EXPECT_FALSE(LinkSPIRVModules(ViewOf(frame), {ViewOf(library)}, &linked, &error));
  EXPECT_NE(error.find("different signatures"), std::string::npos) << error;
}

TEST(SPIRVLinkerTest, RejectsAnOpcodeTheLinkerDoesNotAccept) {
  auto frame = Frame();
  auto library = Library();
  Append(&library, 29, {11, 2});  // OpTypeRuntimeArray: in the grammar, not accepted
  std::vector<uint32_t> linked = {};
  std::string error = {};
  EXPECT_FALSE(LinkSPIRVModules(ViewOf(frame), {ViewOf(library)}, &linked, &error));
  EXPECT_NE(error.find("opcode 29"), std::string::npos) << error;
}

TEST(SPIRVLinkerTest, SharesExtInstImportAndNullConstantAcrossModules) {
  auto frame = Frame();
  auto first = LibraryNamed("op");
  auto second = LibraryNamed("op2");
  std::vector<uint32_t> linked = {};
  std::string error = {};
  ASSERT_TRUE(LinkSPIRVModules(ViewOf(frame), {ViewOf(first), ViewOf(second)}, &linked, &error))
      << error;
  // Both libraries import GLSL.std.450, so one declaration serves both.
  EXPECT_EQ(CountOpcode(linked, OP_EXT_INST_IMPORT), 1u);
  EXPECT_EQ(CountOpcode(linked, 46), 1u);  // OpConstantNull
}

TEST(SPIRVLinkerTest, KeepsTwoImportsWhoseNamesShareAFirstWord) {
  auto frame = Frame();
  auto first = LibraryNamed("op", "NonSemantic.DebugPrintf");
  auto second = LibraryNamed("op2", "NonSemantic.ShaderDebugInfo100");
  std::vector<uint32_t> linked = {};
  std::string error = {};
  ASSERT_TRUE(LinkSPIRVModules(ViewOf(frame), {ViewOf(first), ViewOf(second)}, &linked, &error))
      << error;
  // A key that reads only the first word of a name would fold these two onto one import.
  EXPECT_EQ(CountOpcode(linked, OP_EXT_INST_IMPORT), 2u);
}

TEST(SPIRVLinkerTest, RejectsAnInstructionWhoseWordCountRunsPastTheEnd) {
  auto frame = Frame();
  // The closing OpFunctionEnd claims five words where one remains.
  frame.back() = (5u << 16) | 56;
  auto library = Library();
  std::vector<uint32_t> linked = {};
  std::string error = {};
  EXPECT_FALSE(LinkSPIRVModules(ViewOf(frame), {ViewOf(library)}, &linked, &error));
  EXPECT_FALSE(error.empty());
}

TEST(SPIRVLinkerTest, RejectsInvalidIdBounds) {
  auto frame = Frame();
  auto library = Library();
  std::vector<uint32_t> linked = {};
  std::string error = {};
  for (auto bound : {0u, 15u, 0x400000u}) {
    frame[3] = bound;
    EXPECT_FALSE(LinkSPIRVModules(ViewOf(frame), {ViewOf(library)}, &linked, &error)) << bound;
    EXPECT_NE(error.find("bound"), std::string::npos) << error;
  }
}

TEST(SPIRVLinkerTest, RejectsAnIdBeyondTheModulesBound) {
  auto frame = Frame();
  // The frame's bound is 20; the float type now claims an id the bound does not cover.
  for (size_t offset = 5; offset < frame.size();) {
    const auto header = frame[offset];
    const auto wordCount = header >> 16;
    if (wordCount == 0) {
      break;
    }
    if ((header & 0xFFFFu) == OP_TYPE_FLOAT) {
      frame[offset + 1] = 99;
    }
    offset += wordCount;
  }
  auto library = Library();
  std::vector<uint32_t> linked = {};
  std::string error = {};
  EXPECT_FALSE(LinkSPIRVModules(ViewOf(frame), {ViewOf(library)}, &linked, &error));
  EXPECT_NE(error.find("beyond its bound"), std::string::npos) << error;
}

}  // namespace tgfx
