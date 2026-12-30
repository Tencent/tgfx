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
//  Unless required by applicable law or agreed to in writing, software distributed under
//  the license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
//  KIND, either express or implied. see the license for the specific language governing
//  permissions and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <type_traits>
#include "BlurShader.h"
#include "FieldShader.h"
#include "MixShader.h"

// Existing GLSL clients initialize the descriptor with just the source and stage.
using LegacyDescriptor = decltype(tgfx::ShaderModuleDescriptor{"code",
                                                               tgfx::ShaderStage::Fragment});
static_assert(std::is_same_v<LegacyDescriptor, tgfx::ShaderModuleDescriptor>);

static_assert(sizeof(MixShader::Shared) == 96);
static_assert(offsetof(FieldShader::Params, offsetof) == 0);
static_assert(offsetof(MixShader::Shared, opacity) == 12);
static_assert(offsetof(MixShader::Shared, transform) == 16);
static_assert(offsetof(MixShader::Shared, weights) == 64);
static_assert(sizeof(MixShader::Light) == 16);
static_assert(offsetof(MixShader::Params, lights) == 16);
static_assert(sizeof(MixShader::Params) == 48);
static_assert(MixShader::Uniforms::Shared != MixShader::Uniforms::Params);
static_assert(MixShader::Textures::sourceImage != MixShader::Textures::extraImage);
static_assert(BlurShader::Textures::sourceImage == 0);
using Setup = bool (*)(tgfx::GPU*, tgfx::RenderPipelineDescriptor*);
static_assert(std::is_same_v<decltype(&MixShader::Setup), Setup>);
static_assert(std::is_same_v<decltype(&BlurShader::Setup), Setup>);
