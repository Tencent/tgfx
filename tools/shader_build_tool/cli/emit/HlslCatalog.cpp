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

#include "cli/emit/HlslCatalog.h"
#include <map>
#include <string>
#include "cli/emit/TranslatedCatalog.h"

namespace tgfx {

bool BuildCatalogHlsl(const std::vector<CatalogEntry>& entries, StageCompiler* compiler,
                      std::map<std::string, std::string>* hlslByName, std::string* support,
                      std::string* error) {
  CatalogOptions options = {};
  options.language = ShaderLibraryLanguage::HLSL;
  options.section = "HLSL section";
  return BuildTranslatedCatalog(entries, compiler, options, hlslByName, support, support, nullptr,
                                error);
}

}  // namespace tgfx
