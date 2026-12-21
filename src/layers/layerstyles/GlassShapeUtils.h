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

#include "layers/processors/GlassShapeGeometryFragmentProcessor.h"
#include "tgfx/core/Path.h"
#include "tgfx/core/RRect.h"
#include "tgfx/layers/layerstyles/LayerStyleInput.h"

namespace tgfx {

struct GlassShapeInfo {
  GlassShapeType type = GlassShapeType::AlphaMask;
  float cornerRadius = 0.0f;
  RRect shapeRRect = {};
  Path shapePath = {};
  bool hasPath = false;
};

/**
 * Detects whether the layer's fill surface is a regular shape (RoundedRect or Ellipse) that can use
 * the analytical SDF path. Only fill-only shapes take the analytical path; any stroked content falls
 * back to AlphaMask, which reads the sampled recording's alpha.
 */
GlassShapeInfo DetectGlassShape(const LayerStyleInput& input);

}  // namespace tgfx
