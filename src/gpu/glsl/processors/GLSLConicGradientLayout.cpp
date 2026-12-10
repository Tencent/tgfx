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

#include "GLSLConicGradientLayout.h"

namespace tgfx {
PlacementPtr<ConicGradientLayout> ConicGradientLayout::Make(BlockAllocator* allocator,
                                                            Matrix matrix, float bias,
                                                            float scale) {
  return allocator->make<GLSLConicGradientLayout>(matrix, bias, scale);
}

GLSLConicGradientLayout::GLSLConicGradientLayout(Matrix matrix, float bias, float scale)
    : ConicGradientLayout(matrix, bias, scale) {
}

void GLSLConicGradientLayout::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  auto uniformHandler = args.uniformHandler;
  auto biasName = uniformHandler->addUniform("Bias", UniformFormat::Float, ShaderStage::Fragment);
  auto scaleName = uniformHandler->addUniform("Scale", UniformFormat::Float, ShaderStage::Fragment);
  auto coordName = fragBuilder->emitPerspTextCoord((*args.transformedCoords)[0]);
  if (args.coordFunc) {
    coordName = args.coordFunc(coordName);
  }
  coordName = applyCoordDisplacement(args, coordName);
  fragBuilder->codeAppendf("highp float angle = atan(-%s.y, -%s.x);", coordName.c_str(),
                           coordName.c_str());
  fragBuilder->codeAppendf("highp float t = ((angle * 0.15915494309180001 + 0.5) + %s) * %s;",
                           biasName.c_str(), scaleName.c_str());
  fragBuilder->codeAppendf("%s = vec4(t, 1.0, 0.0, 0.0);", args.outputColor.c_str());
}

void GLSLConicGradientLayout::onSetData(UniformData* /*vertexUniformData*/,
                                        UniformData* fragmentUniformData) const {
  fragmentUniformData->setData("Bias", bias);
  fragmentUniformData->setData("Scale", scale);
  setCoordDisplacementData(fragmentUniformData);
}
}  // namespace tgfx
