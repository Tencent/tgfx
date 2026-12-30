///////////////////////////////////////////////////////////////////////////////////////////////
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
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <cstdint>
#include <string>
#include "gpu/shaders/contract/ShaderLibraryBundleFormat.h"

namespace tgfx {

/// Checks the entire serialized bundle size, including alignment padding, before compression.
bool CheckBundleSize(uint64_t size, std::string* error);

/// Wraps one serialized v3 shader library bundle in the outer container the runtime embeds. A zlib
/// payload that does not shrink the bundle falls back to the raw form, so the container never
/// grows. The compressed bytes are decompressed and compared with the input before they are
/// accepted.
bool PackBundleContainer(const std::string& bundle, ShaderLibraryCompression compression,
                         std::string* container, std::string* error);

}  // namespace tgfx
