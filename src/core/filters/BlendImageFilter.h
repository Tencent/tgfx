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

#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Shader.h"

namespace tgfx {
class BlendImageFilter : public ImageFilter {
 public:
  BlendImageFilter(BlendMode blendMode, std::shared_ptr<Shader> shader)
      : blendMode(blendMode), shader(std::move(shader)) {
  }

  /**
   * Masks the shader with the input image's alpha before blending it over the same sample.
   */
  static std::shared_ptr<ImageFilter> MakeClipped(BlendMode mode, std::shared_ptr<Shader> shader);

  bool clipToInput = false;
  BlendMode blendMode;
  std::shared_ptr<Shader> shader;

 protected:
  Type type() const override {
    return Type::Blend;
  }

  bool writeKey(BytesKey* key) const override;

  PlacementPtr<FragmentProcessor> asFragmentProcessor(std::shared_ptr<Image> source,
                                                      const FPArgs& args,
                                                      const SamplingOptions& sampling,
                                                      SrcRectConstraint constraint,
                                                      const Matrix* uvMatrix) const override;
};
}  // namespace tgfx
