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

#include "GainEffect.h"
#include <cstring>
#include "GainShader.h"
#include "tgfx/gpu/RuntimeEffect.h"

namespace example {
namespace {
using namespace tgfx;

template <typename T>
std::shared_ptr<GPUBuffer> Upload(GPU* gpu, const T& value, uint32_t usage) {
  auto buffer = gpu->createBuffer(sizeof(value), usage);
  auto bytes = buffer ? buffer->map() : nullptr;
  if (!bytes) {
    return nullptr;
  }
  std::memcpy(bytes, &value, sizeof(value));
  buffer->unmap();
  return buffer;
}

class GainEffect final : public RuntimeEffect {
 public:
  explicit GainEffect(float gain) : gain(gain) {
  }

  bool onDraw(CommandEncoder* encoder, const std::vector<std::shared_ptr<Texture>>& inputs,
              std::shared_ptr<Texture> output, const Point& offset) const override {
    auto gpu = encoder->gpu();
    RenderPipelineDescriptor pipelineDesc = {};
    if (!GainShader::Setup(gpu, &pipelineDesc)) {
      return false;
    }
    pipelineDesc.vertex.bufferLayouts = {VertexBufferLayout({{"position", VertexFormat::Float2}})};
    pipelineDesc.fragment.colorAttachments.push_back({});
    pipelineDesc.fragment.colorAttachments[0].format = output->format();
    auto pipeline = gpu->createRenderPipeline(pipelineDesc);
    constexpr float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    auto vertices = Upload(gpu, quad, GPUBufferUsage::VERTEX);
    GainShader::Params params = {};
    params.offset[0] = offset.x;
    params.offset[1] = offset.y;
    // Alpha-only textures store coverage in the red channel.
    params.gain = output->format() == PixelFormat::ALPHA_8 ? 1.0f : gain;
    auto uniforms = Upload(gpu, params, GPUBufferUsage::UNIFORM);
    auto sampler = gpu->createSampler({});
    if (!pipeline || !vertices || !uniforms || !sampler) {
      return false;
    }

    auto pass = encoder->beginRenderPass(
        RenderPassDescriptor(output, LoadAction::Clear, StoreAction::Store));
    if (!pass) {
      return false;
    }
    pass->setPipeline(pipeline);
    pass->setVertexBuffer(0, vertices);
    pass->setUniformBuffer(GainShader::Uniforms::Params, uniforms, 0, uniforms->size());
    pass->setTexture(GainShader::Textures::sourceImage, inputs[0], sampler);
    pass->draw(PrimitiveType::TriangleStrip, 4);
    pass->end();
    return true;
  }

 private:
  float gain;
};
}  // namespace

std::shared_ptr<tgfx::ImageFilter> MakeGainFilter(float gain) {
  return tgfx::ImageFilter::Runtime(std::make_shared<GainEffect>(gain));
}
}  // namespace example
