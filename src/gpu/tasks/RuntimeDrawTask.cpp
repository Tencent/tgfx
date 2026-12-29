/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2024 Tencent. All rights reserved.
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

#include "RuntimeDrawTask.h"
#include "core/utils/ColorSpaceHelper.h"
#include "gpu/Program.h"
#include "gpu/ProgramInfo.h"
#include "gpu/ProxyProvider.h"
#include "gpu/Quad.h"
#include "gpu/RectsVertexProvider.h"
#include "gpu/ResourceAllocator.h"
#include "gpu/processors/ColorSpaceXFormEffect.h"
#include "gpu/processors/DefaultGeometryProcessor.h"
#include "gpu/processors/TextureEffect.h"
#include "tgfx/core/RenderFlags.h"
#include "tgfx/gpu/RenderPass.h"

namespace tgfx {
RuntimeDrawTask::RuntimeDrawTask(BlockAllocator* allocator,
                                 std::shared_ptr<RenderTargetProxy> target,
                                 std::vector<RuntimeInputTexture> inputs,
                                 std::shared_ptr<RuntimeEffect> effect, const Point& offset)
    : RenderTask(allocator), target(std::move(target)), effect(std::move(effect)), offset(offset) {
  auto context = this->target->getContext();
  inputTextures.reserve(inputs.size());
  for (auto& source : inputs) {
    inputTextures.push_back({std::move(source.textureProxy), std::move(source.colorSpace)});
    auto& input = inputTextures.back();
    const auto& textureProxy = input.textureProxy;
    if (textureProxy != nullptr) {
      auto maskRect = Rect::MakeWH(textureProxy->width(), textureProxy->height());
      auto maskVertexProvider = RectsVertexProvider::MakeFrom(allocator, maskRect, AAType::None);
      input.vertexProxy = context->proxyProvider()->createVertexBufferProxy(
          std::move(maskVertexProvider), RenderFlags::DisableAsyncTask);
    }
  }
}

void RuntimeDrawTask::prepare(ResourceAllocator* resources) {
  // RuntimeEffect::onDraw() may retain the underlying textures beyond this task.
  resources->acquire(target, ResourceUsage::MayEscape);
  for (auto& input : inputTextures) {
    resources->acquire(input.textureProxy, ResourceUsage::MayEscape);
    resources->acquire(input.vertexProxy);
  }
}

void RuntimeDrawTask::execute(CommandEncoder* encoder) {
  std::vector<std::shared_ptr<Texture>> inputs = {};
  inputs.reserve(inputTextures.size());
  for (size_t i = 0; i < inputTextures.size(); i++) {
    auto textureView =
        GetFlatTextureView(allocator, encoder, inputTextures[i], inputTextures[0].colorSpace);
    if (textureView == nullptr) {
      LOGE("RuntimeDrawTask::execute() Failed to get the input %d texture view!", i);
      return;
    }
    // The cache tracks the view, so a texture retained by onDraw must keep its view alive.
    // This also covers temporary views created by GetFlatTextureView during encoding.
    inputs.emplace_back(textureView, textureView->getTexture().get());
  }
  auto renderTarget = target->getRenderTarget();
  if (renderTarget == nullptr) {
    LOGE("RuntimeDrawTask::execute() Failed to get the render target!");
    return;
  }
  std::shared_ptr<Texture> output(renderTarget, renderTarget->getRenderTexture().get());
  if (!effect->onDraw(encoder, inputs, output, offset)) {
    LOGE("RuntimeDrawTask::execute() Failed to draw the runtime effect!");
  }
}

std::shared_ptr<TextureView> RuntimeDrawTask::GetFlatTextureView(
    BlockAllocator* allocator, CommandEncoder* encoder, const Input& input,
    std::shared_ptr<ColorSpace> dstColorSpace) {
  auto textureView = input.textureProxy ? input.textureProxy->getTextureView() : nullptr;
  if (textureView == nullptr) {
    return nullptr;
  }
  if (!textureView->isYUV() && textureView->getTexture()->type() == TextureType::TwoD &&
      textureView->origin() == ImageOrigin::TopLeft &&
      !NeedConvertColorSpace(input.colorSpace, dstColorSpace)) {
    return textureView;
  }
  auto vertexBuffer = input.vertexProxy ? input.vertexProxy->getBuffer() : nullptr;
  if (vertexBuffer == nullptr) {
    return nullptr;
  }
  auto context = textureView->getContext();
  auto renderTargetProxy = RenderTargetProxy::Make(
      context, textureView->width(), textureView->height(), textureView->isAlphaOnly(), 1,
      textureView->hasMipmaps(), ImageOrigin::TopLeft, BackingFit::Exact);
  if (renderTargetProxy == nullptr) {
    LOGE("RuntimeDrawTask::getFlatTexture() Failed to create the render target!");
    return nullptr;
  }
  auto renderTarget = renderTargetProxy->getRenderTarget();
  if (renderTarget == nullptr) {
    LOGE("RuntimeDrawTask::GetFlatTextureView() Failed to get the render target!");
    return nullptr;
  }
  auto colorProcessor = TextureEffect::Make(allocator, input.textureProxy, {}, nullptr, false);
  if (colorProcessor == nullptr) {
    LOGE("RuntimeDrawTask::getFlatTexture() Failed to create the color processor!");
    return nullptr;
  }
  if (!textureView->isAlphaOnly() && NeedConvertColorSpace(input.colorSpace, dstColorSpace)) {
    auto xformEffect =
        ColorSpaceXformEffect::Make(allocator, input.colorSpace.get(), AlphaType::Premultiplied,
                                    dstColorSpace.get(), AlphaType::Premultiplied);
    colorProcessor =
        FragmentProcessor::Compose(allocator, std::move(colorProcessor), std::move(xformEffect));
  }
  auto geometryProcessor = DefaultGeometryProcessor::Make(
      allocator, {}, renderTarget->width(), renderTarget->height(), AAType::None, {}, {});
  std::vector fragmentProcessors = {colorProcessor.get()};
  ProgramInfo programInfo(renderTarget.get(), geometryProcessor.get(),
                          std::move(fragmentProcessors), 1, nullptr, BlendMode::Src);
  auto program = programInfo.getProgram();
  if (program == nullptr) {
    LOGE("RuntimeDrawTask::GetFlatTextureView() Failed to get the program!");
    return nullptr;
  }
  // Prepare bindings before opening the pass so a failure leaves the encoder available.
  auto bindings = programInfo.prepareBindings(program.get());
  if (!bindings) {
    LOGE("RuntimeDrawTask::GetFlatTextureView() Failed to prepare the bindings!");
    return nullptr;
  }
  RenderPassDescriptor descriptor(renderTarget->getRenderTexture());
  auto renderPass = encoder->beginRenderPass(descriptor);
  if (renderPass == nullptr) {
    LOGE("RuntimeDrawTask::GetFlatTextureView() Failed to initialize the render pass!");
    return nullptr;
  }
  renderPass->setPipeline(program->getPipeline());
  bindings->bind(renderPass.get());
  renderPass->setVertexBuffer(0, vertexBuffer->gpuBuffer(), input.vertexProxy->offset());
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->end();
  return renderTarget->asTextureView();
}

}  // namespace tgfx
