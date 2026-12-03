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
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/emit/OpValue.h"
#include "gpu/ir/OperatorManifest.h"

namespace tgfx {

/// The C++ declaration of the alpha-to-coverage text read
/// (src/gpu/shaders/glsl/fn/source/tgfx_text_coverage_from_alpha.inc):
///   vec4 tgfxTextCoverageFromAlpha(vec4 texel)
/// Consumed by GLSLAtlasTextGeometryProcessor on the sampled atlas texel.
struct TextCoverageFromAlphaOp {
#define TGXX_TEXT_COVERAGE_INPUTS(X) X(Float4, texel)

  TGFX_OP_DEFINE(TGXX_TEXT_COVERAGE_INPUTS, Float4, TextCoverageFromAlpha,
                 "tgfxTextCoverageFromAlpha", "fn/source/tgfx_text_coverage_from_alpha.inc")
};
#undef TGXX_TEXT_COVERAGE_INPUTS

}  // namespace tgfx
