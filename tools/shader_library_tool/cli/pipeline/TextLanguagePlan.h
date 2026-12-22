/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License, Version 3.0 (the "License"); you may not use this file
//  except in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. See the License for the specific language governing permissions and
//  limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>
#include "compile/ShaderStage.h"
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"
namespace tgfx {

class StageCompiler;

/// The top-level blocks one translated catalog module is cut into: the functions the runtime links
/// by name, and the module-scope declarations the translator emitted beside them.
struct TranslatedBlocks {
  std::vector<std::string> functions = {};
  std::vector<std::string> declarations = {};
};

/// Compiles the catalog module to raw SPIR-V. The pipeline canonicalizes the result before any
/// translator reads it.
using CatalogCompileFn = bool (*)(StageCompiler* compiler, ShaderStageType stageType,
                                  const std::string& module, std::vector<uint32_t>* spirv,
                                  std::string* error);

/// Translates canonical SPIR-V into the language's text.
using CatalogTranslateFn = bool (*)(StageCompiler* compiler, const std::vector<uint32_t>& spirv,
                                    std::string* text, std::string* error);

/// Cuts a translated module into its top-level blocks.
using CatalogBlockCollectorFn = bool (*)(const std::string& text, TranslatedBlocks* blocks,
                                         std::string* error);

/// Repairs the translated blocks for the runtime's calling convention. Runs before the blocks are
/// named, so an adapter can rewrite signatures and call shapes freely.
using CatalogBlockAdapterFn = bool (*)(const std::set<std::string>& catalogNames,
                                       TranslatedBlocks* blocks, std::string* error);

/// The declaration a top-level block introduces; empty when the block declares no name.
using CatalogBlockNameFn = std::string (*)(const std::string& block);

/// A whole-section check over the linked entries, run after linking (MSL: the translator's texture
/// spelling).
using CatalogSectionCheckFn = bool (*)(const std::map<std::string, std::string>& entries,
                                       std::string* error);

/// Everything the text-language pipeline needs to know about one language, as data: how its
/// catalog module is compiled and translated, how the translated text is cut into blocks, which
/// adapter repairs the translator's output, how a block's declared name is found, and what the
/// section carries beside the linked entries. A new text backend adds one instance and never a
/// branch in the pipeline.
struct TextLanguagePlan {
  /// The section this plan fills.
  ShaderLibraryLanguage language = ShaderLibraryLanguage::GLSL;
  /// The prefix every error of this section carries, e.g. "WGSL section".
  const char* section = "";
  /// The defines the catalog module is compiled with ("#define WEBGPU\n" for WGSL, "" otherwise).
  const char* defines = "";
  CatalogCompileFn compile = nullptr;
  CatalogTranslateFn translate = nullptr;
  CatalogBlockCollectorFn collectBlocks = nullptr;
  CatalogBlockAdapterFn adapt = nullptr;
  CatalogBlockNameFn functionName = nullptr;
  /// The namer for declaration blocks; null when the language puts every block in the function
  /// list.
  CatalogBlockNameFn declarationName = nullptr;
  CatalogSectionCheckFn checkEntries = nullptr;
  /// An entry the section always carries beside the linked ones, under a name no catalog function
  /// can claim (MSL's array wrapper); null when the section carries none.
  const char* constantEntryName = nullptr;
  const char* constantEntryText = nullptr;
};

}  // namespace tgfx
