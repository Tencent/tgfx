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

#include "core/filters/TextureImageFilter.h"
#include "core/shaders/CustomShader.h"
#include "tgfx/core/BytesKey.h"

namespace tgfx {

/**
 * Internal Shader that exposes the compatibility grain FBM as a reusable child shader.
 */
class TextureGrainNoiseShader : public CustomShader {
 public:
  DEFINE_CUSTOM_SHADER_CLASS_ID

  static std::shared_ptr<Shader> Make(const TextureGrainParams& params);

  explicit TextureGrainNoiseShader(const TextureGrainParams& params);

 protected:
  bool isEqual(const Shader* shader) const override;
  bool writeParameters(BytesKey* key) const override;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(
      const FPArgs& args, const Matrix* uvMatrix,
      const std::shared_ptr<ColorSpace>& dstColorSpace) const override;

 private:
  TextureGrainParams params = {};
};

}  // namespace tgfx
