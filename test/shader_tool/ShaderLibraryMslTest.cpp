//////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
//////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include "ScratchDir.h"
#include "cli/BuildCommand.h"
#include "cli/catalog/CatalogScan.h"
#include "cli/pipeline/CatalogPipeline.h"
#include "cli/pipeline/MslLanguagePlan.h"
#include "cli/pipeline/WgslLanguagePlan.h"
#include "compile/StageCompiler.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

const std::string RealShaderDir = std::string(TGFX_SOURCE_DIR) + "/src/gpu/shaders/glsl";

uint32_t ReadU32(const std::vector<uint8_t>& data, size_t offset) {
  return static_cast<uint32_t>(data[offset]) | (static_cast<uint32_t>(data[offset + 1]) << 8) |
         (static_cast<uint32_t>(data[offset + 2]) << 16) |
         (static_cast<uint32_t>(data[offset + 3]) << 24);
}

struct SectionView {
  uint32_t language = 0;
  uint32_t functionCount = 0;
  uint32_t entryOffset = 0;
  uint32_t poolOffset = 0;
};

std::vector<SectionView> SectionsOf(const std::vector<uint8_t>& data) {
  std::vector<SectionView> sections = {};
  const uint32_t sectionCount = ReadU32(data, 16);
  for (uint32_t index = 0; index < sectionCount; ++index) {
    const size_t at =
        SHADER_LIBRARY_BUNDLE_HEADER_SIZE + index * SHADER_LIBRARY_BUNDLE_SECTION_SIZE;
    SectionView section = {};
    section.language = ReadU32(data, at);
    section.functionCount = ReadU32(data, at + 4);
    section.entryOffset = ReadU32(data, at + 8);
    section.poolOffset = ReadU32(data, at + 12);
    sections.push_back(section);
  }
  return sections;
}

std::string SourceOf(const std::vector<uint8_t>& data, const SectionView& section,
                     const std::string& name) {
  for (uint32_t index = 0; index < section.functionCount; ++index) {
    const size_t entry = section.entryOffset + index * SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE;
    const uint32_t nameOffset = ReadU32(data, entry);
    const uint32_t sourceOffset = ReadU32(data, entry + 4);
    const uint32_t sourceSize = ReadU32(data, entry + 8);
    const std::string entryName(
        reinterpret_cast<const char*>(data.data() + section.poolOffset + nameOffset));
    if (entryName != name) {
      continue;
    }
    return std::string(
        reinterpret_cast<const char*>(data.data() + section.poolOffset + sourceOffset), sourceSize);
  }
  return "";
}

std::vector<uint8_t> ReadBundle(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)),
                            std::istreambuf_iterator<char>());
  if (data.size() < SHADER_LIBRARY_CONTAINER_HEADER_SIZE ||
      std::memcmp(data.data(), SHADER_LIBRARY_CONTAINER_MAGIC,
                  sizeof(SHADER_LIBRARY_CONTAINER_MAGIC) - 1) != 0) {
    return data;
  }
  // These writer tests use the default raw container, so the payload is the unchanged v3 bundle.
  if (ReadU32(data, 12) != static_cast<uint32_t>(ShaderLibraryCompression::None)) {
    return {};
  }
  const auto storedSize = ReadU32(data, 16);
  if (storedSize != data.size() - SHADER_LIBRARY_CONTAINER_HEADER_SIZE) {
    return {};
  }
  return {data.begin() + SHADER_LIBRARY_CONTAINER_HEADER_SIZE, data.end()};
}

TEST(ShaderLibraryMslTest, WritesAMslSectionBesideTheGlslSection) {
  ScratchDir scratch("library_msl");
  const std::string bundlePath = scratch.dir() + "/shader_library.bundle";
  StageCompiler compiler;
  std::string error;
  ASSERT_TRUE(WriteShaderLibraryBundle(RealShaderDir, bundlePath, &compiler,
                                       ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL) |
                                           ShaderLibraryLanguageMask(ShaderLibraryLanguage::MSL),
                                       &error, nullptr))
      << error;

  const auto data = ReadBundle(bundlePath);
  ASSERT_FALSE(data.empty());
  ASSERT_GE(data.size(), SHADER_LIBRARY_BUNDLE_HEADER_SIZE);

  const auto sections = SectionsOf(data);
  ASSERT_EQ(sections.size(), 2u);
  EXPECT_EQ(sections[0].language, static_cast<uint32_t>(ShaderLibraryLanguage::GLSL));
  EXPECT_EQ(sections[1].language, static_cast<uint32_t>(ShaderLibraryLanguage::MSL));
  // The array wrapper is the one block outside the requires graph: the printer pulls it on its
  // uniform-block test. The translator's helpers are ordinary entries the functions that call them
  // require.
  EXPECT_FALSE(SourceOf(data, sections[1], "__msl_array_support__").empty());
  EXPECT_TRUE(SourceOf(data, sections[1], "__msl_helpers__").empty());
  EXPECT_FALSE(SourceOf(data, sections[1], "mod").empty());

  // A function the MSL section keeps, translated under its own name.
  const auto repeatBlend = SourceOf(data, sections[1], "tgfxTiledRepeatBlendBoth");
  ASSERT_FALSE(repeatBlend.empty());
  EXPECT_NE(repeatBlend.find("tgfxTiledRepeatBlendBoth"), std::string::npos);
  // The swizzle helper reaches the glass operators through the dependency closure: the refraction
  // operators read it through the shared sample helper, the UDF geometry reads it directly.
  const auto readSwizzle = SourceOf(data, sections[0], "tgfxReadSwizzle");
  ASSERT_FALSE(readSwizzle.empty());
  EXPECT_NE(SourceOf(data, sections[0], "tgfxGlassRefractionSample").find("tgfxReadSwizzle"),
            std::string::npos);
  EXPECT_NE(SourceOf(data, sections[0], "tgfxGlassUDFGeometry").find("tgfxReadSwizzle"),
            std::string::npos);
  const auto perlin = SourceOf(data, sections[0], "tgfxPerlinNoiseFractal");
  ASSERT_FALSE(perlin.empty());
  EXPECT_NE(perlin.find("octave < 255"), std::string::npos)
      << "the constant bound must cover the public 1-255 octave range";

  std::vector<CatalogEntry> entries;
  ASSERT_TRUE(CollectCatalogEntries(RealShaderDir, &entries, &error, nullptr)) << error;
  std::string source;
  for (const auto& entry : entries) {
    if (entry.sourceName() == "tgfxTransferTF") source = SourceOf(data, sections[1], entry.name);
  }
  ASSERT_FALSE(source.empty());
  EXPECT_NE(source.find("tgfxTransferTF"), std::string::npos);
  EXPECT_NE(source.find("float3"), std::string::npos);
  EXPECT_EQ(source.find("main0"), std::string::npos);
  EXPECT_EQ(source.find("#include"), std::string::npos);
}

TEST(ShaderLibraryMslTest, WritesOnlyTheRequestedMslSection) {
  ScratchDir scratch("library_msl_only");
  const std::string bundlePath = scratch.dir() + "/shader_library.bundle";
  StageCompiler compiler;
  std::string error;
  ASSERT_TRUE(WriteShaderLibraryBundle(RealShaderDir, bundlePath, &compiler,
                                       ShaderLibraryLanguageMask(ShaderLibraryLanguage::MSL),
                                       &error, nullptr))
      << error;

  const auto data = ReadBundle(bundlePath);
  ASSERT_FALSE(data.empty());
  const auto sections = SectionsOf(data);
  ASSERT_EQ(sections.size(), 1u);
  EXPECT_EQ(sections[0].language, static_cast<uint32_t>(ShaderLibraryLanguage::MSL));
  EXPECT_FALSE(SourceOf(data, sections[0], "__msl_array_support__").empty());
  EXPECT_TRUE(SourceOf(data, sections[0], "__msl_helpers__").empty());
  EXPECT_FALSE(SourceOf(data, sections[0], "mod").empty());
}

TEST(ShaderLibraryMslTest, RejectsABundleWithoutAnyRequestedSection) {
  ScratchDir scratch("library_no_section");
  StageCompiler compiler;
  std::string error;
  EXPECT_FALSE(WriteShaderLibraryBundle(RealShaderDir, scratch.dir() + "/shader_library.bundle",
                                        &compiler, 0, &error, nullptr));
  EXPECT_NE(error.find("requests no language section"), std::string::npos) << error;
}

#ifdef TGFX_SHADER_TOOL_HAS_TINT
TEST(ShaderLibraryMslTest, KeepsRawAndWgslModulesIndependentInEitherOrder) {
  ScratchDir scratch("catalog_order");
  scratch.write(
      "fn/sample.glsl",
      "//@op\nvec4 ReadTint(sampler2D tex, vec2 uv) { return textureLod(tex, uv, 0.0); }\n");
  std::vector<CatalogEntry> entries;
  std::string error;
  ASSERT_TRUE(CollectCatalogEntries(scratch.dir(), &entries, &error, nullptr)) << error;
  const auto msl = MslLanguagePlan();
  const auto wgsl = WgslLanguagePlan();
  StageCompiler firstCompiler, secondCompiler;
  CatalogPipeline rawFirst(&firstCompiler, scratch.dir());
  CatalogPipeline wgslFirst(&secondCompiler, scratch.dir());
  LinkedSection firstMsl, secondMsl, firstWgsl, secondWgsl;
  ASSERT_TRUE(rawFirst.run(entries, msl, &firstMsl, &error)) << error;
  ASSERT_TRUE(rawFirst.run(entries, wgsl, &secondWgsl, &error)) << error;
  ASSERT_TRUE(wgslFirst.run(entries, wgsl, &firstWgsl, &error)) << error;
  ASSERT_TRUE(wgslFirst.run(entries, msl, &secondMsl, &error)) << error;
  EXPECT_EQ(firstMsl.entries, secondMsl.entries);
  EXPECT_EQ(firstMsl.requires, secondMsl.requires);
  EXPECT_EQ(firstWgsl.entries, secondWgsl.entries);
  EXPECT_EQ(firstWgsl.requires, secondWgsl.requires);
  ASSERT_EQ(firstWgsl.entries.count("tgfxReadTint"), 1u);
  const auto& text = firstWgsl.entries.at("tgfxReadTint");
  EXPECT_NE(text.find("texture_2d<"), std::string::npos) << text;
  EXPECT_NE(text.find(": sampler"), std::string::npos) << text;
}
#endif

TEST(ShaderLibraryMslTest, BranchesKeepSamplerParametersInScope) {
  ScratchDir scratch("sampler scope");
  scratch.write(
      "fn/sample.glsl",
      "vec4 branch(sampler2D tex, vec2 uv) { if (uv.x > 0.5) { return textureLod(tex, uv, 0.0); } "
      "else if (uv.y > 0.5) { return textureLod(tex, uv.yx, 0.0); } return textureLod(tex, uv.xx, "
      "0.0); }\n"
      "//@op\nvec4 BranchSample(sampler2D tex, vec2 uv) { return branch(tex, uv); }\n");
  StageCompiler compiler;
  std::string error;
  if (!WriteShaderLibraryBundle(scratch.dir(), scratch.dir() + "/shader_library.bundle", &compiler,
                                ShaderLibraryLanguageMask(ShaderLibraryLanguage::WGSL), &error,
                                nullptr)) {
    if (error.find("WebGPU translation is unavailable") != std::string::npos) {
      GTEST_SKIP() << error;
    }
    FAIL() << error;
  }
  const auto data = ReadBundle(scratch.dir() + "/shader_library.bundle");
  ASSERT_GE(data.size(), SHADER_LIBRARY_BUNDLE_HEADER_SIZE);
  const auto sections = SectionsOf(data);
  ASSERT_EQ(sections.size(), 1u);
  ASSERT_EQ(sections[0].language, static_cast<uint32_t>(ShaderLibraryLanguage::WGSL));
  const auto entry = SourceOf(data, sections[0], "tgfxBranchSample");
  const auto start = entry.find("tgfxLocal");
  ASSERT_NE(start, std::string::npos) << entry;
  const auto end = entry.find('(', start);
  ASSERT_NE(end, std::string::npos);
  const auto body = SourceOf(data, sections[0], entry.substr(start, end - start));
  ASSERT_NE(body.find("texture_2d<"), std::string::npos) << body;
  ASSERT_NE(body.find(": sampler"), std::string::npos) << body;
  size_t samples = 0;
  for (size_t pos = 0; (pos = body.find("textureSampleLevel(", pos)) != std::string::npos; ++pos) {
    ++samples;
  }
  EXPECT_EQ(samples, 3u) << body;
}

TEST(ShaderLibraryMslTest, RejectsOutputParametersBeforeTranslation) {
  ScratchDir scratch("output parameters");
  StageCompiler compiler;
  for (const auto* source : {"float adjust(inout float x) { return ++x; }\n",
                             "//@export\nfloat adjust(out float x) { x = 1.0; return x; }\n"}) {
    scratch.write("fn/adjust.glsl",
                  std::string(source) +
                      "//@op\nfloat AdjustValue(float x) { float y = adjust(x); return y + x; }\n");
    std::string error;
    EXPECT_FALSE(WriteShaderLibraryBundle(scratch.dir(), scratch.dir() + "/shader_library.bundle",
                                          &compiler,
                                          ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL) |
                                              ShaderLibraryLanguageMask(ShaderLibraryLanguage::MSL),
                                          &error, nullptr));
    EXPECT_NE(error.find("cannot use out or inout"), std::string::npos) << error;
  }
}

TEST(ShaderLibraryMslTest, LocatesEveryCatalogError) {
  ScratchDir scratch("catalog locations");
  scratch.write("fn/add.glsl", "//@op\nfloat Add(float x) { return x + unknown; }\n");
  scratch.write("fn/gain.glsl", "//@op\nfloat Gain(float x) {\n  return x * missing;\n}\n");
  StageCompiler compiler;
  std::string error;
  ASSERT_FALSE(WriteShaderLibraryBundle(
      scratch.dir(), scratch.dir() + "/shader_library.bundle", &compiler,
      ShaderLibraryLanguageMask(ShaderLibraryLanguage::MSL), &error, nullptr));
  auto root = std::filesystem::absolute(scratch.dir()).generic_string();
  EXPECT_NE(error.find(root + "/fn/add.glsl:2: error:"), std::string::npos) << error;
  EXPECT_NE(error.find(root + "/fn/gain.glsl:3: error:"), std::string::npos) << error;
  EXPECT_NE(error.find("  |   return x * missing;\n  |              ^"), std::string::npos)
      << error;
}

TEST(ShaderLibraryMslTest, ChecksAffectedOperatorsAndTheirDependenciesWithoutPublishing) {
  ScratchDir scratch("affected operators");
  scratch.write("fn/base.glsl", "//@export\nfloat baseValue(float x) { return x; }\n");
  scratch.write("fn/edit.glsl", "//@export\nfloat edited(float x) { return baseValue(x); }\n");
  scratch.write("fn/mid.glsl", "//@export\nfloat mid(float x) { return edited(x); }\n");
  scratch.write("fn/use.glsl", "//@op\nfloat Use(float x) { return mid(x); }\n");
  scratch.write("fn/other.glsl",
                "//@op\nfloat Other(float x) { return baseValue(x) + missing; }\n");
  StageCompiler compiler;
  std::string error;
  auto check = [&](const std::string& file, const std::string& out = "") {
    error.clear();
    return WriteShaderLibraryBundle(scratch.dir(), out, &compiler,
                                    ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL), &error,
                                    nullptr, ShaderLibraryCompression::None, true, file);
  };
  EXPECT_TRUE(check("fn/edit.glsl")) << error;
  EXPECT_FALSE(check("fn/base.glsl"));
  EXPECT_NE(error.find("other.glsl:2:"), std::string::npos) << error;
  EXPECT_FALSE(check("fn/missing.glsl"));
  EXPECT_NE(error.find("no reachable"), std::string::npos) << error;
  scratch.write("fn/use.glsl", "//@op\nfloat Use(float x) { return mid(x) + badValue; }\n");
  EXPECT_FALSE(check("fn/edit.glsl"));
  EXPECT_NE(error.find("use.glsl:2:"), std::string::npos) << error;
  EXPECT_EQ(error.find("other.glsl:"), std::string::npos) << error;
  const auto out = scratch.dir() + "/partial.bundle";
  EXPECT_FALSE(check("fn/edit.glsl", out));
  EXPECT_NE(error.find("partial bundle"), std::string::npos) << error;
  EXPECT_FALSE(std::filesystem::exists(out));
  EXPECT_FALSE(std::filesystem::exists(scratch.dir() + "/GeneratedOps.gen.h"));
}

TEST(ShaderLibraryMslTest, ReturnsValidationAndUnusedHelperWarningsToTheCaller) {
  ScratchDir scratch("library_warnings");
  scratch.write("fn/gain.glsl",
                "//@op\nfloat Gain(float x){return x;}\n"
                "float unused(float x){return x;}\n");
  std::string error;
  std::vector<std::string> warnings;
  ASSERT_TRUE(WriteShaderLibraryBundle(
      scratch.dir(), scratch.dir() + "/shader_library.bundle", nullptr,
      ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL), &error, &warnings))
      << error;
  ASSERT_EQ(warnings.size(), 2u);
  EXPECT_EQ(warnings[0], "GLSL catalog checked without compiler semantic validation");
  EXPECT_NE(warnings[1].find("unused helper unused"), std::string::npos) << warnings[1];
}

TEST(ShaderLibraryMslTest, WritesTheValueOnlyRepeatBlendToWgsl) {
  ScratchDir scratch("library_wgsl");
  const std::string bundlePath = scratch.dir() + "/shader_library.bundle";
  StageCompiler compiler;
  std::string error;
  if (!WriteShaderLibraryBundle(RealShaderDir, bundlePath, &compiler,
                                ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL) |
                                    ShaderLibraryLanguageMask(ShaderLibraryLanguage::WGSL),
                                &error, nullptr)) {
    if (error.find("WebGPU translation is unavailable") != std::string::npos) {
      GTEST_SKIP() << error;
    }
    FAIL() << error;
  }

  const auto data = ReadBundle(bundlePath);
  ASSERT_FALSE(data.empty());
  const auto sections = SectionsOf(data);
  ASSERT_EQ(sections.size(), 2u);
  EXPECT_EQ(sections[0].language, static_cast<uint32_t>(ShaderLibraryLanguage::GLSL));
  EXPECT_EQ(sections[1].language, static_cast<uint32_t>(ShaderLibraryLanguage::WGSL));

  // Sampling happens in the caller. Only the four values and seam errors reach this function.
  const auto blend = SourceOf(data, sections[1], "tgfxTiledRepeatBlendBoth");
  ASSERT_FALSE(blend.empty());
  EXPECT_NE(blend.find("mix("), std::string::npos);
  EXPECT_EQ(blend.find("texture"), std::string::npos);
  EXPECT_EQ(blend.find("sampler"), std::string::npos);
}

TEST(ShaderLibraryMslTest, TheSupportEntryCarriesNoFunctionText) {
  ScratchDir scratch("library_msl_support");
  const std::string bundlePath = scratch.dir() + "/shader_library.bundle";
  StageCompiler compiler;
  std::string error;
  ASSERT_TRUE(WriteShaderLibraryBundle(RealShaderDir, bundlePath, &compiler,
                                       ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL) |
                                           ShaderLibraryLanguageMask(ShaderLibraryLanguage::MSL),
                                       &error, nullptr))
      << error;

  const auto data = ReadBundle(bundlePath);
  ASSERT_FALSE(data.empty());
  const auto sections = SectionsOf(data);
  ASSERT_EQ(sections.size(), 2u);
  for (const auto* name : {"__msl_array_support__", "mod"}) {
    const std::string support = SourceOf(data, sections[1], name);
    ASSERT_FALSE(support.empty());
    EXPECT_EQ(support.find("main0"), std::string::npos);
    EXPECT_EQ(support.find("#include"), std::string::npos);
  }
}

// Each translated helper travels once: the dedupe compares whole blocks, so a block that happens
// to sit inside another cannot hide it. The unsafe-array prelude is the visible case -- it opens
// the array support text and must never appear twice.
TEST(ShaderLibraryMslTest, CarriesEachSupportBlockExactlyOnce) {
  ScratchDir scratch("library_msl_dedupe");
  const std::string bundlePath = scratch.dir() + "/shader_library.bundle";
  StageCompiler compiler;
  std::string error;
  ASSERT_TRUE(WriteShaderLibraryBundle(RealShaderDir, bundlePath, &compiler,
                                       ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL) |
                                           ShaderLibraryLanguageMask(ShaderLibraryLanguage::MSL),
                                       &error, nullptr))
      << error;

  const auto data = ReadBundle(bundlePath);
  ASSERT_FALSE(data.empty());
  const auto sections = SectionsOf(data);
  ASSERT_EQ(sections.size(), 2u);
  const std::string support = SourceOf(data, sections[1], "__msl_array_support__");
  ASSERT_FALSE(support.empty());
  const std::string preludeHead = "template<typename T, size_t Num>";
  const auto first = support.find(preludeHead);
  ASSERT_NE(first, std::string::npos);
  EXPECT_EQ(support.find(preludeHead, first + 1), std::string::npos);
}

std::vector<std::string> NamesOf(const std::vector<uint8_t>& data, const SectionView& section) {
  std::vector<std::string> names = {};
  for (uint32_t index = 0; index < section.functionCount; ++index) {
    const size_t entry = section.entryOffset + index * SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE;
    const uint32_t nameOffset = ReadU32(data, entry);
    names.emplace_back(
        reinterpret_cast<const char*>(data.data() + section.poolOffset + nameOffset));
  }
  return names;
}

// The bundle is a build artifact other machines and the CI cache key on: the same sources must
// produce the same bytes, and every section must be ordered by name so the directory iteration
// order of the file system cannot reach it.
TEST(ShaderLibraryMslTest, OrdersEverySectionByNameAndReproducesTheSameBytes) {
  ScratchDir scratch("library_order");
  StageCompiler firstCompiler, secondCompiler;
  std::string error;
  const std::string firstPath = scratch.dir() + "/first.bundle";
  const std::string secondPath = scratch.dir() + "/second.bundle";
  const auto languages = ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL) |
                         ShaderLibraryLanguageMask(ShaderLibraryLanguage::MSL) |
                         ShaderLibraryLanguageMask(ShaderLibraryLanguage::HLSL) |
                         ShaderLibraryLanguageMask(ShaderLibraryLanguage::SPIRV);
  ASSERT_TRUE(WriteShaderLibraryBundle(RealShaderDir, firstPath, &firstCompiler, languages, &error,
                                       nullptr))
      << error;
  ASSERT_TRUE(WriteShaderLibraryBundle(RealShaderDir, secondPath, &secondCompiler, languages,
                                       &error, nullptr))
      << error;
  const auto first = ReadBundle(firstPath);
  const auto second = ReadBundle(secondPath);
  ASSERT_FALSE(first.empty());
  EXPECT_EQ(first.size(), second.size());
  EXPECT_TRUE(first == second) << "two runs of the same sources produced different bundle bytes";
  const auto sections = SectionsOf(first);
  ASSERT_FALSE(sections.empty());
  for (const auto& section : sections) {
    auto names = NamesOf(first, section);
    // The support prelude entries trail the catalog functions by design; the functions them-
    // selves are the part the iteration order used to reach.
    names.erase(std::remove_if(names.begin(), names.end(),
                               [](const std::string& name) { return name.rfind("__", 0) == 0; }),
                names.end());
    EXPECT_TRUE(std::is_sorted(names.begin(), names.end()))
        << "section " << section.language << " is not in name order";
  }
}

// The Vulkan route links the SPIR-V words in place, so every pool the writer lays out must start
// on a word boundary; one pool of any length would drag every later pool off it. The loader
// refuses a misaligned module, so this is the writer's side of the guarantee the loader asserts.
TEST(ShaderLibraryMslTest, PadsEveryPoolOntoAWordBoundary) {
  ScratchDir scratch("library_pool_alignment");
  StageCompiler compiler;
  std::string error;
  const std::string bundlePath = scratch.dir() + "/shader_library.bundle";
  ASSERT_TRUE(WriteShaderLibraryBundle(RealShaderDir, bundlePath, &compiler,
                                       ShaderLibraryLanguageMask(ShaderLibraryLanguage::GLSL) |
                                           ShaderLibraryLanguageMask(ShaderLibraryLanguage::MSL) |
                                           ShaderLibraryLanguageMask(ShaderLibraryLanguage::SPIRV),
                                       &error, nullptr))
      << error;
  const auto data = ReadBundle(bundlePath);
  ASSERT_FALSE(data.empty());
  const auto sections = SectionsOf(data);
  ASSERT_FALSE(sections.empty());
  for (const auto& section : sections) {
    EXPECT_EQ(section.poolOffset % sizeof(uint32_t), 0u)
        << "section " << section.language << " starts its pool off a word boundary";
  }
}

}  // namespace
}  // namespace tgfx
