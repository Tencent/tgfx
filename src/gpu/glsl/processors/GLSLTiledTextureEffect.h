/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include <optional>
#include "gpu/processors/TiledTextureEffect.h"

namespace tgfx {
class GLSLTiledTextureEffect : public TiledTextureEffect {
 public:
  GLSLTiledTextureEffect(std::shared_ptr<TextureProxy> proxy, const SamplerState& samplerState,
                         SrcRectConstraint constraint, const Matrix& uvMatrix,
                         const std::optional<Rect>& subset);

  void emitCode(EmitArgs& args) const override;

  bool describeTiledRead(EmitArgs& args, SamplerHandle sampler,
                         TiledReadDescription* description) const override;

 private:
  struct UniformIds {
    ValueID subset = INVALID_VALUE_ID;
    ValueID clamp = INVALID_VALUE_ID;
    ValueID dimensions = INVALID_VALUE_ID;
  };

  /// Which of the three sampling uniforms this draw declares. Both the declaration and the upload
  /// read this, so the two cannot drift onto different conditions the way two hand-written tests
  /// can -- the clamp test used to read one expression on the declaration side and another on the
  /// upload side.
  struct UniformFlags {
    bool subset = false;
    bool clamp = false;
    bool dimension = false;
  };

  UniformFlags uniformFlags(const Sampling& sampling, const TextureView* textureView,
                            const bool useClamp[2]) const;

  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  static bool ShaderModeRequiresUnormCoord(TiledTextureEffect::ShaderMode m);

  static bool ShaderModeUsesSubset(TiledTextureEffect::ShaderMode m);

  static bool ShaderModeUsesClamp(TiledTextureEffect::ShaderMode m);

  UniformIds initUniform(EmitArgs& args, const TextureView* textureView, const Sampling& sampling,
                         const bool useClamp[2]) const;
};
}  // namespace tgfx
