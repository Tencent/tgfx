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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "gpu/ir/ProgramIR.h"
#ifdef TGFX_USE_ZLIB
#include "zlib.h"
#endif
#include "gpu/printers/ShaderLanguageNaming.h"
#include "gpu/shaders/ShaderLibraryBundle.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"
#include "gtest/gtest.h"

namespace tgfx {
namespace {

#ifndef TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES
#define TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES "glsl"
#endif

bool LanguageFromName(const std::string& name, ShaderLibraryLanguage* language) {
  if (name == "glsl") {
    *language = ShaderLibraryLanguage::GLSL;
    return true;
  }
  if (name == "msl") {
    *language = ShaderLibraryLanguage::MSL;
    return true;
  }
  if (name == "hlsl") {
    *language = ShaderLibraryLanguage::HLSL;
    return true;
  }
  if (name == "wgsl") {
    *language = ShaderLibraryLanguage::WGSL;
    return true;
  }
  if (name == "spirv") {
    *language = ShaderLibraryLanguage::SPIRV;
    return true;
  }
  return false;
}

// A name the bundle has no section for fails the test: a typo in
// TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES would otherwise read as "spirv" and make the section check
// pass against the wrong expectation.
std::vector<ShaderLibraryLanguage> ExpectedBundleLanguages() {
  std::vector<ShaderLibraryLanguage> languages = {};
  std::string names = TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES;
  size_t start = 0;
  while (start <= names.size()) {
    const auto comma = names.find(',', start);
    const auto end = comma == std::string::npos ? names.size() : comma;
    const auto name = names.substr(start, end - start);
    ShaderLibraryLanguage language = ShaderLibraryLanguage::GLSL;
    if (!LanguageFromName(name, &language)) {
      ADD_FAILURE() << "TGFX_TEST_EXPECTED_BUNDLE_LANGUAGES names the unknown language '" << name
                    << "'";
      return {};
    }
    languages.push_back(language);
    if (comma == std::string::npos) {
      break;
    }
    start = comma + 1;
  }
  return languages;
}

}  // namespace

TEST(ShaderLibraryBundleTest, EmbeddedBundleCarriesExactlyTheRequestedSections) {
  const auto& bundle = ShaderLibraryBundle::Get();
  ASSERT_TRUE(bundle.valid());
  const auto expected = ExpectedBundleLanguages();
  ASSERT_FALSE(expected.empty());
  const ShaderLibraryLanguage allLanguages[] = {
      ShaderLibraryLanguage::GLSL, ShaderLibraryLanguage::MSL, ShaderLibraryLanguage::HLSL,
      ShaderLibraryLanguage::WGSL, ShaderLibraryLanguage::SPIRV};
  for (const auto language : allLanguages) {
    const bool requested = std::find(expected.begin(), expected.end(), language) != expected.end();
    EXPECT_EQ(bundle.hasLanguage(language), requested)
        << "language: " << static_cast<int>(language);
    if (requested) {
      EXPECT_GT(bundle.functionCount(language), 0u);
    }
  }
}

TEST(ShaderLibraryBundleTest, ResolvesLumaByOperatorID) {
  const auto expected = ExpectedBundleLanguages();
  ASSERT_FALSE(expected.empty());
  const auto language = expected.front();
  if (language == ShaderLibraryLanguage::SPIRV) {
    const auto* module = ShaderLibraryBundle::Get().operatorModules().Find(OperatorID::Luma);
    ASSERT_NE(module, nullptr);
    ASSERT_GT(module->spirvCount, 5u);
    EXPECT_EQ(module->spirv[0], 0x07230203u);
    return;
  }
  std::string text = {};
  StageIR stage;
  auto& call = stage.nodes.emplace_back();
  call.kind = IRNodeKind::Call;
  call.aux = static_cast<uint32_t>(OperatorID::Luma);
  stage.calls.push_back(0);
  ASSERT_TRUE(ShaderLibraryBundle::Get().appendStage(language, stage, &text));
  EXPECT_FALSE(text.empty());
  EXPECT_NE(text.find("tgfxLuma"), std::string::npos);
}

TEST(ShaderLibraryBundleTest, DeduplicatesRepeatedRootsAndRejectsInvalidCallsAtomically) {
  for (auto language : ExpectedBundleLanguages()) {
    if (language == ShaderLibraryLanguage::SPIRV) continue;
    const auto& bundle = ShaderLibraryBundle::Get();
    StageIR stage;
    IRNode call = {};
    call.kind = IRNodeKind::Call;
    call.aux = static_cast<uint32_t>(OperatorID::XpBlendHue);
    stage.nodes = {call, call};
    stage.calls = {0};
    std::string single;
    ASSERT_TRUE(bundle.appendStage(language, stage, &single));
    ASSERT_FALSE(single.empty());
    stage.calls.push_back(1);
    std::string repeated;
    EXPECT_TRUE(bundle.appendStage(language, stage, &repeated));
    EXPECT_EQ(single, repeated);
    stage.nodes[1].aux = static_cast<uint32_t>(INVALID_OPERATOR_ID);
    EXPECT_FALSE(bundle.appendStage(language, stage, &repeated));
    EXPECT_EQ(single, repeated);
  }
}

TEST(ShaderLibraryBundleTest, ArraySupportIsSpecificToMetal) {
  const auto& bundle = ShaderLibraryBundle::Get();
  std::string text;
  const bool metal = bundle.hasLanguage(ShaderLibraryLanguage::MSL);
  EXPECT_EQ(bundle.appendMslArraySupport(&text), metal);
  EXPECT_EQ(!text.empty(), metal);
}

namespace {

// Whether an operator's signature names a sampler type only OpenGL provides. The sections of the
// other languages cannot carry such a function, so they leave it out instead of storing an empty
// entry, and no program of those backends can reach the symbol.
bool TakesOpenGLOnlySampler(const OperatorDesc& desc) {
  for (const auto& param : desc.params) {
    if (param.type == SLType::Texture2DRectSampler ||
        param.type == SLType::TextureExternalSampler) {
      return true;
    }
  }
  return false;
}

}  // namespace

// The closure gate: every symbol the manifest declares must resolve in every text section this
// build embeds — the lookup ProgramAssembler performs when a draw pulls an operator. The bundle
// bytes and the generated manifest come from the same tool run, so a stale artifact, a skipped
// section or a broken dependency chain would otherwise surface only as a driver-side undefined
// function. The SPIR-V section carries linked modules rather than text, checked at load time.
TEST(ShaderLibraryBundleTest, EveryOperatorSymbolResolvesInEveryRequestedSection) {
  const auto& bundle = ShaderLibraryBundle::Get();
  ASSERT_TRUE(bundle.valid());
  for (const auto language : ExpectedBundleLanguages()) {
    if (language == ShaderLibraryLanguage::SPIRV || !bundle.hasLanguage(language)) {
      continue;
    }
    std::string body = {};
    for (size_t index = 0; index < OperatorCount(); ++index) {
      const auto* desc = OperatorAt(index);
      ASSERT_NE(desc, nullptr);
      ASSERT_NE(desc->linkSymbol, nullptr);
      if (language != ShaderLibraryLanguage::GLSL && TakesOpenGLOnlySampler(*desc)) {
        continue;
      }
      StageIR stage;
      IRNode node;
      node.kind = IRNodeKind::Call;
      node.aux = static_cast<uint32_t>(desc->id);
      stage.nodes.push_back(node);
      stage.calls.push_back(0);
      EXPECT_TRUE(bundle.appendStage(language, stage, &body))
          << "operator '" << (desc->debugName != nullptr ? desc->debugName : "?") << "' symbol '"
          << desc->linkSymbol << "' is not carried by the section for language "
          << static_cast<unsigned>(language);
    }
  }
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
// The loader's failure branches are only reachable through the private constructor. The test build
// enables -fno-access-control (non-MSVC), so the cases below construct bundles directly; MSVC
// builds without the flag skip this block, as the other private-access tests do.

namespace {

void PutU32(std::vector<uint32_t>* words, size_t byteOffset, uint32_t value) {
  std::memcpy(reinterpret_cast<uint8_t*>(words->data()) + byteOffset, &value, sizeof(value));
}

// Builds a bundle the loader accepts, so each case can break exactly one property. The pool holds
// "fn\0" (the name), "\0" (no requires) and the source bytes; the digest covers the whole range
// with its own field left out, the same rule the loader applies.
std::vector<uint32_t> MakeBundle(ShaderLibraryLanguage language, uint32_t sourceOffset,
                                 uint32_t sourceSize = 4,
                                 const char* magic = SHADER_LIBRARY_BUNDLE_MAGIC,
                                 uint32_t version = SHADER_LIBRARY_BUNDLE_VERSION,
                                 bool mismatchLanguageMask = false, uint32_t reserved = 0) {
  constexpr uint32_t POOL_OFFSET = SHADER_LIBRARY_BUNDLE_HEADER_SIZE +
                                   SHADER_LIBRARY_BUNDLE_SECTION_SIZE +
                                   SHADER_LIBRARY_BUNDLE_FUNCTION_SIZE;
  constexpr uint32_t POOL_SIZE = 8;
  constexpr size_t TOTAL_BYTES = POOL_OFFSET + POOL_SIZE;
  std::vector<uint32_t> words(TOTAL_BYTES / sizeof(uint32_t), 0);
  auto* bytes = reinterpret_cast<uint8_t*>(words.data());
  std::memcpy(bytes, magic, 8);
  PutU32(&words, 8, version);
  PutU32(&words, 12, SHADER_LIBRARY_BUNDLE_HEADER_SIZE);
  PutU32(&words, 16, 1);
  PutU32(&words, 20, ShaderLibraryLanguageMask(language) ^ (mismatchLanguageMask ? 2u : 0u));
  PutU32(&words, SHADER_LIBRARY_BUNDLE_HEADER_SIZE + 0, static_cast<uint32_t>(language));
  PutU32(&words, SHADER_LIBRARY_BUNDLE_HEADER_SIZE + 4, 1);
  PutU32(&words, SHADER_LIBRARY_BUNDLE_HEADER_SIZE + 8,
         SHADER_LIBRARY_BUNDLE_HEADER_SIZE + SHADER_LIBRARY_BUNDLE_SECTION_SIZE);
  PutU32(&words, SHADER_LIBRARY_BUNDLE_HEADER_SIZE + 12, POOL_OFFSET);
  PutU32(&words, SHADER_LIBRARY_BUNDLE_HEADER_SIZE + 16, POOL_SIZE);
  PutU32(&words, SHADER_LIBRARY_BUNDLE_HEADER_SIZE + 20, reserved);
  std::memcpy(bytes + POOL_OFFSET, "fn", 2);
  PutU32(&words, POOL_OFFSET + 4, 0x07230203u);
  constexpr uint32_t ENTRY_OFFSET =
      SHADER_LIBRARY_BUNDLE_HEADER_SIZE + SHADER_LIBRARY_BUNDLE_SECTION_SIZE;
  PutU32(&words, ENTRY_OFFSET + 0, 0);
  PutU32(&words, ENTRY_OFFSET + 4, sourceOffset);
  PutU32(&words, ENTRY_OFFSET + 8, sourceSize);
  PutU32(&words, ENTRY_OFFSET + 12, 3);
  uint64_t digest = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET_BASIS;
  const size_t digestEnd = SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET + SHADER_LIBRARY_BUNDLE_DIGEST_SIZE;
  for (size_t index = 0; index < TOTAL_BYTES; ++index) {
    if (index >= SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET && index < digestEnd) {
      continue;
    }
    digest ^= static_cast<uint64_t>(bytes[index]);
    digest *= SHADER_LIBRARY_BUNDLE_DIGEST_PRIME;
  }
  std::memcpy(bytes + SHADER_LIBRARY_BUNDLE_DIGEST_OFFSET, &digest, 8);
  return words;
}

ShaderLibraryBundle MakeFromWords(const std::vector<uint32_t>& words) {
  return ShaderLibraryBundle(reinterpret_cast<const uint8_t*>(words.data()),
                             words.size() * sizeof(uint32_t));
}

std::vector<uint8_t> BytesOf(const std::vector<uint32_t>& words) {
  std::vector<uint8_t> bytes(words.size() * sizeof(uint32_t));
  std::memcpy(bytes.data(), words.data(), bytes.size());
  return bytes;
}

void PutU32Bytes(std::vector<uint8_t>* bytes, size_t offset, uint32_t value) {
  for (size_t index = 0; index < sizeof(uint32_t); ++index) {
    (*bytes)[offset + index] = static_cast<uint8_t>((value >> (index * 8)) & 0xFFu);
  }
}

std::vector<uint8_t> MakeContainer(const std::vector<uint8_t>& payload, uint32_t compression,
                                   size_t uncompressedSize,
                                   uint32_t version = SHADER_LIBRARY_CONTAINER_VERSION) {
  std::vector<uint8_t> container(SHADER_LIBRARY_CONTAINER_HEADER_SIZE + payload.size());
  std::memcpy(container.data(), SHADER_LIBRARY_CONTAINER_MAGIC,
              sizeof(SHADER_LIBRARY_CONTAINER_MAGIC) - 1);
  PutU32Bytes(&container, 8, version);
  PutU32Bytes(&container, 12, compression);
  PutU32Bytes(&container, 16, static_cast<uint32_t>(payload.size()));
  PutU32Bytes(&container, 20, static_cast<uint32_t>(uncompressedSize));
  std::memcpy(container.data() + SHADER_LIBRARY_CONTAINER_HEADER_SIZE, payload.data(),
              payload.size());
  return container;
}

ShaderLibraryBundle MakeFromContainer(const std::vector<uint8_t>& container) {
  return ShaderLibraryBundle(container.data(), container.size(), true);
}

#ifdef TGFX_USE_ZLIB
std::vector<uint8_t> MakeZlibContainer(const std::vector<uint8_t>& inner) {
  uLongf compressedSize = compressBound(static_cast<uLong>(inner.size()));
  std::vector<uint8_t> payload(static_cast<size_t>(compressedSize));
  EXPECT_EQ(compress2(payload.data(), &compressedSize, inner.data(),
                      static_cast<uLong>(inner.size()), Z_BEST_COMPRESSION),
            Z_OK);
  payload.resize(static_cast<size_t>(compressedSize));
  return MakeContainer(payload, static_cast<uint32_t>(ShaderLibraryCompression::Zlib),
                       static_cast<uint32_t>(inner.size()));
}
#endif

}  // namespace

TEST(ShaderLibraryBundleTest, RejectsMalformedDependencyLists) {
  for (const auto* csv : {"missing", "fn", ",fn", "fn,", "fn,,fn"}) {
    ShaderLibraryBundle::Section section;
    section.functions.resize(2);
    const ShaderLibraryBundle::NameIndex names = {{"fn", 0}, {"other", 1}};
    EXPECT_FALSE(section.link(names, {csv, ""})) << csv;
  }
}

TEST(ShaderLibraryBundleTest, RejectsUnknownBinaryRootsBeforePublication) {
  const auto words = MakeBundle(ShaderLibraryLanguage::SPIRV, 4);
  const auto bundle = MakeFromWords(words);
  EXPECT_FALSE(bundle.valid());
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::InvalidCatalog);
  EXPECT_EQ(bundle.operatorModules().Find(OperatorID::Luma), nullptr);
}

TEST(ShaderLibraryBundleTest, RequiresTheOuterContainerForEmbeddedData) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  const auto bundle = ShaderLibraryBundle(inner.data(), inner.size(), true);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::BadMagic);
}

TEST(ShaderLibraryBundleTest, AcceptsARawContainer) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  const auto bundle = MakeFromContainer(
      MakeContainer(inner, static_cast<uint32_t>(ShaderLibraryCompression::None), inner.size()));
  ASSERT_EQ(bundle.status(), ShaderLibraryBundle::Status::Valid)
      << static_cast<int>(bundle.status());
  EXPECT_TRUE(bundle.hasLanguage(ShaderLibraryLanguage::GLSL));
}

TEST(ShaderLibraryBundleTest, RejectsAContainerVersionThisBuildCannotRead) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  const auto bundle = MakeFromContainer(
      MakeContainer(inner, static_cast<uint32_t>(ShaderLibraryCompression::None), inner.size(), 7));
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::VersionMismatch);
}

TEST(ShaderLibraryBundleTest, ReadsVersionBeforeVersionSpecificSizes) {
  auto container = MakeContainer({}, 0, 0, SHADER_LIBRARY_CONTAINER_VERSION + 1);
  EXPECT_EQ(MakeFromContainer(container).status(), ShaderLibraryBundle::Status::VersionMismatch);
  container.resize(sizeof(SHADER_LIBRARY_CONTAINER_MAGIC) - 1 + sizeof(uint32_t));
  EXPECT_EQ(MakeFromContainer(container).status(), ShaderLibraryBundle::Status::VersionMismatch);
  container.pop_back();
  EXPECT_EQ(MakeFromContainer(container).status(), ShaderLibraryBundle::Status::Truncated);
}

TEST(ShaderLibraryBundleTest, RejectsATruncatedContainerHeader) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  auto container =
      MakeContainer(inner, static_cast<uint32_t>(ShaderLibraryCompression::None), inner.size());
  container.resize(SHADER_LIBRARY_CONTAINER_HEADER_SIZE - 1);
  const auto bundle = MakeFromContainer(container);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::Truncated);
}

TEST(ShaderLibraryBundleTest, RejectsAnUnknownContainerCompression) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  const auto bundle = MakeFromContainer(MakeContainer(inner, 7, inner.size()));
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::CompressionUnsupported);
}

TEST(ShaderLibraryBundleTest, RejectsAnOversizedUncompressedPayload) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  const auto bundle =
      MakeFromContainer(MakeContainer(inner, static_cast<uint32_t>(ShaderLibraryCompression::None),
                                      SHADER_LIBRARY_CONTAINER_MAX_UNCOMPRESSED_SIZE + 1));
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::UncompressedSizeTooLarge);
}

TEST(ShaderLibraryBundleTest, RejectsARawContainerWhoseSizesDisagree) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  const auto bundle = MakeFromContainer(MakeContainer(
      inner, static_cast<uint32_t>(ShaderLibraryCompression::None), inner.size() + 4));
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::Truncated);
}

#ifdef TGFX_USE_ZLIB
TEST(ShaderLibraryBundleTest, AcceptsAZlibContainer) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  const auto bundle = MakeFromContainer(MakeZlibContainer(inner));
  ASSERT_EQ(bundle.status(), ShaderLibraryBundle::Status::Valid)
      << static_cast<int>(bundle.status());
  EXPECT_TRUE(bundle.hasLanguage(ShaderLibraryLanguage::GLSL));
}

TEST(ShaderLibraryBundleTest, RejectsACorruptZlibPayload) {
  auto container = MakeZlibContainer(BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4)));
  container.back() ^= 0xFFu;
  const auto bundle = MakeFromContainer(container);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::CompressionFailed);
}

TEST(ShaderLibraryBundleTest, RejectsTrailingBytesAfterTheZlibStream) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  auto container = MakeZlibContainer(inner);
  container.push_back(0);
  PutU32Bytes(&container, 16,
              static_cast<uint32_t>(container.size() - SHADER_LIBRARY_CONTAINER_HEADER_SIZE));
  const auto bundle = MakeFromContainer(container);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::CompressionFailed);
}

TEST(ShaderLibraryBundleTest, RejectsAZlibPayloadThatInflatesToAnotherSize) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  auto container = MakeZlibContainer(inner);
  PutU32Bytes(&container, 20, static_cast<uint32_t>(inner.size() + 4));
  const auto bundle = MakeFromContainer(container);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::CompressionFailed);
}
#else
TEST(ShaderLibraryBundleTest, RejectsZlibWhenThisBuildCannotDecodeIt) {
  const auto inner = BytesOf(MakeBundle(ShaderLibraryLanguage::GLSL, 4));
  const std::vector<uint8_t> payload = {0x78, 0x9c};
  const auto bundle = MakeFromContainer(
      MakeContainer(payload, static_cast<uint32_t>(ShaderLibraryCompression::Zlib), inner.size()));
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::CompressionUnsupported);
}
#endif

TEST(ShaderLibraryBundleTest, RejectsABadMagic) {
  const auto words = MakeBundle(ShaderLibraryLanguage::GLSL, 4, 4, "NOTTGFXS");
  const auto bundle = MakeFromWords(words);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::BadMagic);
  EXPECT_FALSE(bundle.valid());
}

TEST(ShaderLibraryBundleTest, RejectsAVersionThisBuildCannotRead) {
  const auto words = MakeBundle(ShaderLibraryLanguage::GLSL, 4, 4, SHADER_LIBRARY_BUNDLE_MAGIC, 1);
  const auto bundle = MakeFromWords(words);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::VersionMismatch);
}

TEST(ShaderLibraryBundleTest, RejectsATruncatedHeader) {
  const std::vector<uint32_t> words((SHADER_LIBRARY_BUNDLE_HEADER_SIZE / sizeof(uint32_t)) - 1, 0);
  const auto bundle = MakeFromWords(words);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::Truncated);
}

TEST(ShaderLibraryBundleTest, RejectsAHeaderMaskThatDisagreesWithItsSections) {
  const auto words = MakeBundle(ShaderLibraryLanguage::GLSL, 4, 4, SHADER_LIBRARY_BUNDLE_MAGIC,
                                SHADER_LIBRARY_BUNDLE_VERSION, true);
  const auto bundle = MakeFromWords(words);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::LanguageMaskMismatch);
  EXPECT_FALSE(bundle.valid());
}

TEST(ShaderLibraryBundleTest, RejectsNonzeroReservedSectionWord) {
  const auto words = MakeBundle(ShaderLibraryLanguage::GLSL, 4, 4, SHADER_LIBRARY_BUNDLE_MAGIC,
                                SHADER_LIBRARY_BUNDLE_VERSION, false, 1);
  EXPECT_EQ(MakeFromWords(words).status(), ShaderLibraryBundle::Status::InvalidCatalog);
}

TEST(ShaderLibraryBundleTest, RejectsAnEditedDigest) {
  auto words = MakeBundle(ShaderLibraryLanguage::GLSL, 4);
  // Flip one pool byte: the structure still parses, so only the digest can object.
  auto* bytes = reinterpret_cast<uint8_t*>(words.data());
  bytes[words.size() * sizeof(uint32_t) - 1] ^= 0xFFu;
  const auto bundle = MakeFromWords(words);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::DigestMismatch);
}

#if !DEBUG
TEST(ShaderLibraryBundleTest, RejectsAMisalignedSpirvModule) {
  // Offset 5 puts the module one byte off a word boundary. Debug builds assert instead, so this
  // case only runs in a release configuration.
  const auto words = MakeBundle(ShaderLibraryLanguage::SPIRV, 5, 1);
  const auto bundle = MakeFromWords(words);
  EXPECT_EQ(bundle.status(), ShaderLibraryBundle::Status::BadAlignment);
}
#endif

#endif  // TGFX_TEST_ACCESS_PRIVATE

}  // namespace tgfx
