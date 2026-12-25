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

#pragma once

#include <cstdint>

namespace tgfx {

/**
 * Given a sequence of UTF-8 bytes from *ptr to end, return the first unicode codepoint. Rejects
 * overlong, surrogate, out-of-range, invalid, and truncated sequences. On success, *ptr is
 * incremented to point at the next codepoint's start. If invalid UTF-8 is encountered, set *ptr
 * to end and return -1. U+0000 is a valid codepoint.
 */
int32_t NextStrictUTF8(const char** ptr, const char* end);

}  // namespace tgfx
