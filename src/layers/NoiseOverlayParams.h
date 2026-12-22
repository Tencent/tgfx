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
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

namespace tgfx {

enum class NoiseOverlayMode {
  Mono,
  Duo,
  Multi,
};

struct NoiseOverlayParams {
  NoiseOverlayMode mode = NoiseOverlayMode::Mono;
  float darkLowerThreshold = 0.0f;
  float darkUpperThreshold = 0.0f;
  float brightLowerThreshold = 0.0f;
  float brightUpperThreshold = 0.0f;
  float opacity = 1.0f;

  bool operator==(const NoiseOverlayParams& other) const {
    return mode == other.mode && darkLowerThreshold == other.darkLowerThreshold &&
           darkUpperThreshold == other.darkUpperThreshold &&
           brightLowerThreshold == other.brightLowerThreshold &&
           brightUpperThreshold == other.brightUpperThreshold && opacity == other.opacity;
  }
};

}  // namespace tgfx
