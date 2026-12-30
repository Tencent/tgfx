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
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

// The shader tool and the runtime share a handful of headers, and the sharing only stays safe while
// it stays narrow. These tests read the #include lines of the sources and fail when the narrowness
// is lost, so a boundary is kept by a test instead of by remembering it:
//
//   contract layer   constants and pure functions; includes the standard library and nothing else
//        ^
//   declaration layer   the shader families and their permutation domains
//        ^
//   both shader tools     may include the two layers above and nothing else of the runtime
//
// Without the second rule the tool could start to depend on a runtime class, and with it on a GPU
// context it has no use for. Without the first, a "constant" header could grow a dependency and
// drag the same thing in through a side door.
//
// A second boundary sits inside the runtime and is checked here for the same reason: src/gpu/emit
// spells the IR for the backends and reads it, so src/gpu/ir must never reach back into it.
//
// Inside the tool the sublayers depend one way only: main drives cli, cli drives compile, compile
// drives core, and the console belongs to the command line alone.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "ScratchDir.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

const std::string SourceDir = TGFX_SOURCE_DIR;

struct Include {
  std::string target;
  bool system = false;  // <...> rather than "..."
};

// The includes of one file, in order. A line is an include when it starts with #include after
// optional white space; the ones in comments are not part of any build, so they are skipped.
std::vector<Include> IncludesOf(const std::string& path) {
  std::vector<Include> includes;
  std::ifstream file(path);
  std::string line;
  bool inBlockComment = false;
  while (std::getline(file, line)) {
    if (inBlockComment) {
      auto end = line.find("*/");
      if (end == std::string::npos) {
        continue;
      }
      inBlockComment = false;
      line = line.substr(end + 2);
    }
    auto start = line.find_first_not_of(" \t");
    if (start == std::string::npos) {
      continue;
    }
    if (line.compare(start, 2, "/*") == 0 && line.find("*/", start) == std::string::npos) {
      inBlockComment = true;
      continue;
    }
    // "#include" may have white space between the hash and the keyword.
    if (line[start] != '#') {
      continue;
    }
    auto keyword = line.find_first_not_of(" \t", start + 1);
    if (keyword == std::string::npos || line.compare(keyword, 7, "include") != 0) {
      continue;
    }
    auto open = line.find_first_of("<\"", keyword + 7);
    if (open == std::string::npos) {
      continue;
    }
    auto close = line.find(line[open] == '<' ? '>' : '"', open + 1);
    if (close == std::string::npos) {
      continue;
    }
    includes.push_back({line.substr(open + 1, close - open - 1), line[open] == '<'});
  }
  return includes;
}

std::vector<std::string> FilesIn(const std::string& dir, const std::set<std::string>& extensions) {
  // Recursive: the tool's sources sit in sublayer directories (core/, compile/, ...), and a
  // boundary test that skips a sublayer does not check it at all.
  std::vector<std::string> files;
  for (const auto& item : std::filesystem::recursive_directory_iterator(dir)) {
    if (item.is_regular_file() && extensions.count(item.path().extension().string()) > 0) {
      files.push_back(item.path().string());
    }
  }
  std::sort(files.begin(), files.end());
  return files;
}

std::string NameOf(const std::string& path) {
  return std::filesystem::path(path).filename().string();
}

// The path of a file relative to dir, with '/' separators on every platform. The directory
// iterator hands back the native separator, so a prefix test spelled with '/' stops matching on
// Windows and a boundary check that depends on it passes without checking anything. Every caller
// that turns a path into a sublayer or into a console owner goes through here.
std::string RelativeTo(const std::string& file, const std::string& dir) {
  auto normalized = file;
  std::replace(normalized.begin(), normalized.end(), '\\', '/');
  auto prefix = dir;
  std::replace(prefix.begin(), prefix.end(), '\\', '/');
  if (!prefix.empty() && prefix.back() == '/') {
    prefix.pop_back();
  }
  if (normalized.rfind(prefix + "/", 0) == 0) {
    return normalized.substr(prefix.size() + 1);
  }
  return normalized;
}

// The headers of the runtime that the tool may include. Every one of them is a contract header or
// part of the declaration layer; adding to this list is a decision about the architecture, not a
// convenience, and it belongs in a review of its own.
const std::set<std::string>& AllowedRuntimeHeaders() {
  static const std::set<std::string> allowed = {
      // contract layer
      "gpu/shaders/contract/ShaderLibraryBundleFormat.h",
      "gpu/shaders/contract/WGSLReservedWords.h",
      "gpu/ShaderBindingContract.h",
      "gpu/spirv/SPIRVOperandLayout.h",
      "gpu/spirv/SPIRVOperands.h",
      // declaration layer
      // the shader type vocabulary the generated glue spells
      "gpu/SLType.h",
  };
  return allowed;
}

// The contract headers: constants and pure functions shared by the tool and the runtime.
const std::vector<std::string>& ContractHeaders() {
  static const std::vector<std::string> headers = {
      "gpu/shaders/contract/ShaderLibraryBundleFormat.h",
      "gpu/shaders/contract/WGSLReservedWords.h",
      // The binding and naming constants the tool and the runtime share; it lives at the src/gpu
      // top level because it survives the contract directory's retirement.
      "gpu/ShaderBindingContract.h",
      // The SPIR-V operand layouts: the tool checks every operator module against the opcodes a
      // linker accepts, and the linker reads the layouts to remap ids. It is generated from the
      // SPIR-V grammar, so it is constants and pure functions and nothing else.
      "gpu/spirv/SPIRVOperandLayout.h",
      "gpu/spirv/SPIRVOperands.h",
  };
  return headers;
}

// Headers and libraries the tool uses that are not part of the project.
bool IsThirdParty(const std::string& target) {
  return target == "spirv_cross.hpp" || target == "spirv_msl.hpp" || target == "spirv_glsl.hpp" ||
         target == "spirv_parser.hpp" || target.rfind("shaderc/", 0) == 0 ||
         target.rfind("src/tint/", 0) == 0 || target.rfind("spirv", 0) == 0;
}

std::string ToolDir() {
  return SourceDir + "/tools/shader_library_tool";
}

std::vector<std::string> ShaderToolSources() {
  auto files = FilesIn(ToolDir(), {".cpp", ".h"});
  const auto programDir = SourceDir + "/tools/shader_program_tool";
  for (const auto& file : FilesIn(programDir, {".cpp", ".h"})) {
    const auto relative = RelativeTo(file, programDir);
    // The example consumes the runtime API. Generated sources belong to the consuming project.
    if (relative.rfind("example/", 0) == 0 || relative.rfind("generated/", 0) == 0 ||
        relative.rfind("build/", 0) == 0 || relative.find("CMakeFiles/") != std::string::npos) {
      continue;
    }
    files.push_back(file);
  }
  return files;
}

std::string IRDir() {
  return SourceDir + "/src/gpu/ir";
}

enum class Layer { Root, Cli, Compile, Core };

const char* LayerName(Layer layer) {
  switch (layer) {
    case Layer::Root:
      return "root";
    case Layer::Cli:
      return "cli";
    case Layer::Compile:
      return "compile";
    case Layer::Core:
      return "core";
  }
  return "?";
}

// The sublayer a file sits in: the first directory under the tool root, or Root for the files that
// sit in the tool root itself.
Layer SublayerOf(const std::string& file) {
  auto relative = RelativeTo(file, ToolDir());
  auto slash = relative.find('/');
  auto name = slash == std::string::npos ? std::string() : relative.substr(0, slash);
  if (name == "cli") {
    return Layer::Cli;
  }
  if (name == "compile") {
    return Layer::Compile;
  }
  if (name == "core") {
    return Layer::Core;
  }
  return Layer::Root;
}

// The direction map of the tool's sublayers: main drives cli, cli drives compile, compile drives
// core. A sublayer never reaches up. No file may include the command-line entry point.
bool AllowedEdge(Layer from, Layer to) {
  if (from == to) {
    return from != Layer::Root;
  }
  switch (from) {
    case Layer::Root:
      return true;
    case Layer::Cli:
      return to != Layer::Root;
    case Layer::Compile:
      return to == Layer::Core;
    case Layer::Core:
      return false;
  }
  return false;
}

// A header and its implementation form one node. Keep the directory so modules with the same
// filename in different sublayers remain distinct.
using ModuleGraph = std::map<std::string, std::set<std::string>>;

std::string ModuleOf(const std::string& file) {
  auto path = std::filesystem::path(RelativeTo(file, ToolDir())).lexically_normal();
  return path.replace_extension().generic_string();
}

// Finds a cycle by depth first search and returns it as "a -> b -> a", or "" when there is none.
std::string FindCycle(const ModuleGraph& graph, const std::string& node,
                      std::vector<std::string>* path, std::set<std::string>* done) {
  for (size_t i = 0; i < path->size(); ++i) {
    if ((*path)[i] == node) {
      std::string text;
      for (size_t j = i; j < path->size(); ++j) {
        text += (*path)[j] + " -> ";
      }
      return text + node;
    }
  }
  if (done->count(node) > 0) {
    return "";
  }
  path->push_back(node);
  auto found = graph.find(node);
  if (found != graph.end()) {
    for (const auto& next : found->second) {
      auto cycle = FindCycle(graph, next, path, done);
      if (!cycle.empty()) {
        return cycle;
      }
    }
  }
  path->pop_back();
  done->insert(node);
  return "";
}

std::string FindCycle(const ModuleGraph& graph) {
  std::set<std::string> done;
  std::vector<std::string> path;
  for (const auto& entry : graph) {
    auto cycle = FindCycle(graph, entry.first, &path, &done);
    if (!cycle.empty()) {
      return cycle;
    }
  }
  return "";
}

// The files that own the console: the command line itself and the argument parser it delegates the
// usage text to. Every other module returns an error string or a warning and stays silent.
bool OwnsTheConsole(const std::string& relative) {
  return relative == "main.cpp" || relative == "cli/BuildCommand.cpp";
}

}  // namespace

// ---- The tool reaches only the layers it is allowed to --------------------------------------

TEST(LayeringTest, TheToolIncludesOnlyAllowedRuntimeHeaders) {
  size_t checked = 0;
  for (const auto& file : ShaderToolSources()) {
    for (const auto& include : IncludesOf(file)) {
      // Project headers can also be included with angle brackets.
      // An include that resolves inside the tool directory itself names one of the tool's own
      // sublayer headers (core/, compile/, ...), not a runtime header. The "core/" prefix is
      // ambiguous — the runtime has src/core/ — so existence decides, not the spelling.
      if (std::filesystem::exists(ToolDir() + "/" + include.target)) {
        continue;
      }
      bool runtimePath =
          include.target.rfind("gpu/", 0) == 0 || include.target.rfind("core/", 0) == 0 ||
          include.target.rfind("tgfx/", 0) == 0 || include.target.rfind("platform/", 0) == 0;
      if (!runtimePath) {
        continue;
      }
      ++checked;
      EXPECT_EQ(AllowedRuntimeHeaders().count(include.target), 1u)
          << NameOf(file) << " includes " << include.target
          << ", which is not a header the tool may depend on. The tool shares the contract layer "
             "and the declaration layer with the runtime and nothing else; if this one belongs "
             "there, add it to AllowedRuntimeHeaders in this test as a reviewed decision.";
    }
  }
  EXPECT_GT(checked, 0u);
}

TEST(LayeringTest, EveryAllowedHeaderExists) {
  for (const auto& header : AllowedRuntimeHeaders()) {
    EXPECT_TRUE(std::filesystem::exists(SourceDir + "/src/" + header)) << header;
  }
}

TEST(LayeringTest, EveryAllowedHeaderIsUsedByTheTool) {
  // A header on the list that nothing includes any more is a permission nobody needs, and a
  // permission kept around is one that gets used later without a review.
  std::set<std::string> used;
  for (const auto& file : ShaderToolSources()) {
    for (const auto& include : IncludesOf(file)) {
      used.insert(include.target);
    }
  }
  for (const auto& header : AllowedRuntimeHeaders()) {
    // The declaration layer headers are reached through the families the tool links, so they may
    // be used only indirectly; the contract headers must be used by the tool directly.
    if (header.rfind("gpu/shaders/", 0) == 0) {
      continue;
    }
    EXPECT_EQ(used.count(header), 1u) << header << " is allowed but the tool does not include it";
  }
}

// ---- The contract layer stays a contract layer ----------------------------------------------

TEST(LayeringTest, ContractHeadersIncludeOnlyTheStandardLibraryAndEachOther) {
  for (const auto& header : ContractHeaders()) {
    auto path = SourceDir + "/src/" + header;
    ASSERT_TRUE(std::filesystem::exists(path)) << header;
    for (const auto& include : IncludesOf(path)) {
      // A contract header may include the standard library and another contract header —
      // combining pure constants is safe — but nothing else: a runtime class would drag
      // implementation dependencies into the layer the tool shares.
      const auto& contractHeaders = ContractHeaders();
      bool contractInclude = std::find(contractHeaders.begin(), contractHeaders.end(),
                                       include.target) != contractHeaders.end();
      EXPECT_TRUE(include.system || contractInclude)
          << header << " includes the project header " << include.target
          << "; a contract header may include only the standard library and other contract "
             "headers.";
      if (include.system) {
        // A system include that is not the standard library would be a third party dependency.
        EXPECT_EQ(include.target.find('/'), std::string::npos)
            << header << " includes " << include.target;
        EXPECT_EQ(include.target.find('.'), std::string::npos)
            << header << " includes " << include.target << ", which is not a standard header";
      }
    }
  }
}

// ---- The sublayers depend only where the architecture allows ----------------------------------

TEST(LayeringTest, TheSublayersDependOnlyWhereTheArchitectureAllows) {
  // cli/ is one sublayer whatever directory under it a file sits in, so catalog/ and emit/ need no
  // rule of their own. The tool root holds main.cpp alone — the command line.
  std::map<Layer, size_t> filesPerLayer = {};
  const std::string stageCompiler = "compile/StageCompiler";
  ModuleGraph graph;
  size_t crossLayerEdges = 0;
  for (const auto& file : FilesIn(ToolDir(), {".cpp", ".h"})) {
    auto from = SublayerOf(file);
    filesPerLayer[from]++;
    if (from == Layer::Root) EXPECT_EQ(RelativeTo(file, ToolDir()), "main.cpp");
    auto module = ModuleOf(file);
    for (const auto& include : IncludesOf(file)) {
      if (IsThirdParty(include.target)) {
        continue;
      }
      auto path = std::filesystem::path(ToolDir()) / include.target;
      if (!include.system) {
        auto local = std::filesystem::path(file).parent_path() / include.target;
        if (std::filesystem::exists(local)) {
          path = local;
        }
      }
      if (!std::filesystem::exists(path)) {
        continue;
      }
      auto resolved = path.lexically_normal().string();
      auto target = ModuleOf(resolved);
      if (module != target) {
        graph[module].insert(target);
      }
      auto to = SublayerOf(resolved);
      // StageCompiler owns the compiler caches and depends only on the compile primitives.
      if (module == stageCompiler) {
        EXPECT_EQ(to, Layer::Compile) << module << " includes " << include.target;
      }
      if (from != to) {
        crossLayerEdges++;
      }
      EXPECT_TRUE(AllowedEdge(from, to))
          << RelativeTo(file, ToolDir()) << " (sublayer '" << LayerName(from) << "') includes "
          << include.target << " (sublayer '" << LayerName(to) << "')";
    }
  }
  // A separator mismatch once made every file look like a root file, and the direction map then
  // passed without checking a single edge. These counts fail loudly instead of passing vacuously.
  EXPECT_EQ(filesPerLayer[Layer::Root], 1u);
  EXPECT_GT(filesPerLayer[Layer::Cli], 0u);
  EXPECT_GT(filesPerLayer[Layer::Compile], 0u);
  EXPECT_GT(filesPerLayer[Layer::Core], 0u);
  EXPECT_GT(crossLayerEdges, 0u);
  // Direction checks alone cannot detect cycles within one sublayer.
  EXPECT_EQ(graph.count(stageCompiler), 1u);
  EXPECT_EQ(FindCycle(graph), "");
}

TEST(LayeringTest, TheCycleFinderFindsACycle) {
  EXPECT_EQ(FindCycle({{"a", {"b"}}, {"b", {"c"}}, {"c", {"a"}}}), "a -> b -> c -> a");
  EXPECT_EQ(FindCycle({{"a", {"b", "c"}}, {"b", {"c"}}, {"c", {}}}), "");
}

// ---- The scanners themselves ------------------------------------------------------------------

TEST(LayeringTest, TheIncludeScannerReadsRealIncludesOnly) {
  ScratchDir scratch("layering");
  scratch.write("scanner.h",
                "#include <vector>\n"
                "#include \"gpu/Real.h\"\n"
                "  #  include   \"gpu/Indented.h\"\n"
                "// #include \"gpu/LineComment.h\"\n"
                "/*\n#include \"gpu/InsideBlock.h\"\n*/\n"
                "#include \"gpu/AfterBlock.h\"\n"
                "int x = 0;  // #include \"gpu/Trailing.h\"\n");
  auto includes = IncludesOf(scratch.dir() + "/scanner.h");
  std::vector<std::string> targets;
  for (const auto& include : includes) {
    targets.push_back(include.target);
  }
  EXPECT_EQ(targets, (std::vector<std::string>{"vector", "gpu/Real.h", "gpu/Indented.h",
                                               "gpu/AfterBlock.h"}))
      << "the scanner mis-reads the include lines";
}

TEST(LayeringTest, ThePathHelpersAreSeparatorAgnostic) {
  // The directory iterator hands back the native separator, so these helpers normalize before they
  // compare. A caller that spells the prefix itself reintroduces the Windows-only hole. The paths
  // below need not exist: the helpers only read the spelling.
  const std::string dir = ToolDir();
  EXPECT_EQ(RelativeTo(dir + "/cli/emit/BundleSections.cpp", dir), "cli/emit/BundleSections.cpp");
  EXPECT_EQ(RelativeTo(dir + "\\cli\\emit\\BundleSections.cpp", dir),
            "cli/emit/BundleSections.cpp");
  EXPECT_EQ(RelativeTo(dir + "/main.cpp", dir), "main.cpp");
  EXPECT_EQ(RelativeTo(dir + "\\main.cpp", dir), "main.cpp");
  EXPECT_EQ(SublayerOf(dir + "/cli/emit/BundleSections.cpp"), Layer::Cli);
  EXPECT_EQ(SublayerOf(dir + "\\cli\\emit\\BundleSections.cpp"), Layer::Cli);
  EXPECT_EQ(SublayerOf(dir + "\\compile\\StageCompiler.cpp"), Layer::Compile);
  EXPECT_EQ(SublayerOf(dir + "\\core\\FileWriter.cpp"), Layer::Core);
  EXPECT_EQ(SublayerOf(dir + "\\main.cpp"), Layer::Root);
  EXPECT_TRUE(OwnsTheConsole("main.cpp"));
  EXPECT_TRUE(OwnsTheConsole("cli/BuildCommand.cpp"));
  EXPECT_FALSE(OwnsTheConsole("cli/catalog/Dependency.cpp"));
}

// ---- Printing is the cli's job -------------------------------------------------------------

TEST(LayeringTest, NoSublayerPrints) {
  // The command line owns the console: it prints the usage, the errors and the progress. Every
  // other module returns an error string or a warning and stays silent, so a library consumer of
  // the tool's modules never gets a stray std::cerr.
  const auto files = FilesIn(ToolDir(), {".cpp"});
  size_t checked = 0;
  size_t exempted = 0;
  for (const auto& file : files) {
    auto relative = RelativeTo(file, ToolDir());
    if (OwnsTheConsole(relative)) {
      exempted++;
      continue;
    }
    std::ifstream source(file);
    std::stringstream buffer;
    buffer << source.rdbuf();
    const auto text = buffer.str();
    EXPECT_EQ(text.find("std::cout"), std::string::npos)
        << relative << " prints to stdout; return the error and let the cli render it";
    EXPECT_EQ(text.find("std::cerr"), std::string::npos)
        << relative << " prints to stderr; return the warning and let the cli render it";
    checked++;
  }
  EXPECT_GT(checked, 4u) << "the scan did not reach the sublayers";
  EXPECT_EQ(exempted, 2u) << "the console owners are main.cpp and cli/BuildCommand.cpp";
  EXPECT_EQ(checked + exempted, files.size());
}

// ---- The IR layer does not know the emitters ------------------------------------------------

TEST(LayeringTest, TheIRLayerDoesNotIncludeTheEmitters) {
  // src/gpu/emit holds the typed handles and the emission idioms; they read the IR, so the
  // dependency runs one way. A file under src/gpu/ir that reached into emit/ would make the
  // backend-neutral representation depend on the code that spells it for one backend, and the
  // SPIR-V route would then drag the text route's idioms in with it.
  size_t checked = 0;
  for (const auto& file : FilesIn(IRDir(), {".cpp", ".h"})) {
    for (const auto& include : IncludesOf(file)) {
      if (include.system) {
        continue;
      }
      EXPECT_NE(include.target.rfind("gpu/emit/", 0), 0u)
          << NameOf(file) << " includes " << include.target
          << "; the IR layer must stay free of the emitters that spell it";
    }
    checked++;
  }
  EXPECT_GT(checked, 4u) << "the scan did not reach the IR layer";
}

}  // namespace tgfx
