////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License") you may not use this file except in
//  compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the License for the specific language governing permissions
//  and limitations under the License.
//
////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/Program.h"
#include "gpu/ProgramBuilder.h"
#include "gpu/UniformHandler.h"
#include "gpu/VaryingHandler.h"
#include "gpu/glsl/GLSLFragmentShaderBuilder.h"
#include "gpu/glsl/GLSLVertexShaderBuilder.h"

namespace tgfx {
/**
 * The Direct3D 12 route: the same processor walk the GLSL and Metal builders use, with the bodies
 * printed as HLSL. finalize() assembles both stages from the IR, wraps them in the HLSL shells and
 * hands the text to the backend, which compiles it with D3DCompile.
 */
class HLSLProgramBuilder : public ProgramBuilder {
 public:
  static std::shared_ptr<Program> Create(Context* context, const ProgramInfo* programInfo);

 private:
  HLSLProgramBuilder(Context* context, const ProgramInfo* programInfo);

  std::shared_ptr<Program> finalize();

  bool checkSamplerCounts() override;

  UniformHandler* uniformHandler() override {
    return &_uniformHandler;
  }

  const UniformHandler* uniformHandler() const override {
    return &_uniformHandler;
  }

  VaryingHandler* varyingHandler() override {
    return &_varyingHandler;
  }

  VertexShaderBuilder* vertexShaderBuilder() override {
    return &_vertexBuilder;
  }

  FragmentShaderBuilder* fragmentShaderBuilder() override {
    return &_fragBuilder;
  }

  VaryingHandler _varyingHandler;
  UniformHandler _uniformHandler;
  GLSLVertexShaderBuilder _vertexBuilder;
  GLSLFragmentShaderBuilder _fragBuilder;

  friend class ProgramBuilder;
};
}  // namespace tgfx
