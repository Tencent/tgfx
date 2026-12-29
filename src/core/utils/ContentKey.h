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
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "tgfx/core/BytesKey.h"
#include "tgfx/core/Color.h"
#include "tgfx/core/Matrix.h"
#include "tgfx/core/Rect.h"
#include "tgfx/core/SamplingOptions.h"

namespace tgfx {
// Content keys compare signed zeros equally. General-purpose byte keys retain their raw bits.
inline void WriteKeyFloat(BytesKey* key, float value) {
  key->write(value == 0.0f ? 0.0f : value);
}

inline void WriteKeyColor(BytesKey* key, const Color& color) {
  WriteKeyFloat(key, color.red);
  WriteKeyFloat(key, color.green);
  WriteKeyFloat(key, color.blue);
  WriteKeyFloat(key, color.alpha);
}

inline void WriteKeyRect(BytesKey* key, const Rect& rect) {
  WriteKeyFloat(key, rect.left);
  WriteKeyFloat(key, rect.top);
  WriteKeyFloat(key, rect.right);
  WriteKeyFloat(key, rect.bottom);
}

inline void WriteKeyMatrix(BytesKey* key, const Matrix& matrix) {
  for (int i = 0; i < 9; ++i) {
    WriteKeyFloat(key, matrix[i]);
  }
}

inline void WriteKeySampling(BytesKey* key, const SamplingOptions& sampling) {
  key->write(static_cast<uint32_t>(sampling.minFilterMode));
  key->write(static_cast<uint32_t>(sampling.magFilterMode));
  key->write(static_cast<uint32_t>(sampling.mipmapMode));
}
}  // namespace tgfx
