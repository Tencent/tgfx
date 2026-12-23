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
// Converts a quantized zoom scale integer to a float scale.
float ToZoomScaleFloat(int64_t zoomScaleInt, int64_t precision);

// Quantizes a float zoom scale to the given precision.
int64_t ToZoomScaleInt(float zoomScaleFloat, int64_t precision);

// Re-quantizes a zoom scale integer to a different precision.
int64_t ChangeZoomScalePrecision(int64_t zoomScaleInt, int oldPrecision, int newPrecision);

// Returns the coarsest tree level allowed by minFallbackScale, or INT_MAX when unlimited.
int ComputeMaxTreeLevel(int64_t minFallbackScaleInt, int64_t zoomScalePrecision);
}  // namespace tgfx
