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

#include "core/shaders/TextureGrainNoiseShader.h"
#include "core/utils/ContentKey.h"
#include "core/utils/Types.h"
#include "gpu/processors/TextureGrainNoiseFragmentProcessor.h"

namespace tgfx {

std::shared_ptr<Shader> TextureGrainNoiseShader::Make(const TextureGrainParams& params) {
  auto shader = std::make_shared<TextureGrainNoiseShader>(params);
  shader->weakThis = shader;
  return shader;
}

TextureGrainNoiseShader::TextureGrainNoiseShader(const TextureGrainParams& params)
    : CustomShader(ClassID()), params(params) {
}

bool TextureGrainNoiseShader::isEqual(const Shader* shader) const {
  if (Types::Get(shader) != Type::Custom) {
    return false;
  }
  const auto* customShader = static_cast<const CustomShader*>(shader);
  if (customShader->classID() != ClassID()) {
    return false;
  }
  const auto* other = static_cast<const TextureGrainNoiseShader*>(customShader);
  return params.frequencyX == other->params.frequencyX &&
         params.frequencyY == other->params.frequencyY && params.seed == other->params.seed &&
         params.centerInSourcePixels == other->params.centerInSourcePixels &&
         params.sourcePixelsPerLayerUnit == other->params.sourcePixelsPerLayerUnit;
}

bool TextureGrainNoiseShader::writeParameters(BytesKey* key) const {
  WriteKeyFloat(key, params.frequencyX);
  WriteKeyFloat(key, params.frequencyY);
  WriteKeyFloat(key, params.radius);
  key->write(params.seed);
  WriteKeyFloat(key, params.centerInSourcePixels.x);
  WriteKeyFloat(key, params.centerInSourcePixels.y);
  WriteKeyFloat(key, params.sourcePixelsPerLayerUnit);
  key->write(static_cast<uint32_t>(params.preserveInputAlpha ? 1 : 0));
  return true;
}

PlacementPtr<FragmentProcessor> TextureGrainNoiseShader::asFragmentProcessor(
    const FPArgs& args, const Matrix* uvMatrix,
    const std::shared_ptr<ColorSpace>& /*dstColorSpace*/) const {
  auto matrix = uvMatrix != nullptr ? *uvMatrix : Matrix::I();
  return TextureGrainNoiseFragmentProcessor::Make(args.context->drawingAllocator(), args.context,
                                                  params, matrix);
}

}  // namespace tgfx
