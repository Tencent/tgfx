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

#include <string>
#include <vector>
#include "cli/emit/LibrarySection.h"

namespace tgfx {

/// Writes the sections into the bundle byte layout: header, section tables, then each section's
/// pool, with the digest of the whole bundle filled in last. Every pool is padded to a word
/// boundary first, so each pool offset, and the SPIR-V words the Vulkan route links in place,
/// always starts four bytes in. Fails without producing bytes when a language is invalid or
/// repeated, or when any 32-bit offset or size cannot represent the layout.
bool SerializeBundle(std::vector<LibrarySection>& sections, std::string* bundle,
                     std::string* error);

}  // namespace tgfx
