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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/TextureGrainFragmentProcessor.h"

namespace tgfx {

class GLSLTextureGrainFragmentProcessor : public TextureGrainFragmentProcessor {
 public:
  GLSLTextureGrainFragmentProcessor(PlacementPtr<FragmentProcessor> source,
                                    PlacementPtr<FragmentProcessor> originalSource,
                                    PlacementPtr<FragmentProcessor> noise,
                                    const TextureGrainParams& params, bool sourceAlphaOnly);

  void emitCode(EmitArgs& args) const override;

 private:
  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float1, Radius),
                      (Float2, OffsetX),
                      (Float2, OffsetY))
  // clang-format on
};

}  // namespace tgfx
