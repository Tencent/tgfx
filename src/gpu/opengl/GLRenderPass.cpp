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

#include "GLRenderPass.h"
#include "GLSampler.h"
#include "gpu/DrawingManager.h"
#include "gpu/opengl/GLDepthStencilTexture.h"
#include "gpu/opengl/GLGPU.h"
#include "gpu/opengl/GLRenderPipeline.h"
#include "gpu/opengl/GLTexture.h"

namespace tgfx {
GLRenderPass::GLRenderPass(GLGPU* gpu, RenderPassDescriptor descriptor)
    : RenderPass(std::move(descriptor)), _gpu(gpu) {
}

GPU* GLRenderPass::gpu() const {
  return _gpu;
}

bool GLRenderPass::begin() {
  bindFramebuffer();
  auto state = _gpu->state();
  auto gl = _gpu->functions();
  // Scissor starts disabled so a stale rect from a previous pass cannot restrict the clears
  // below and leave stale pixels outside it. It is only enabled around the stencil clear when
  // clearScissor is set, and re-applied per draw via setScissorRect().
  state->setEnabled(GL_SCISSOR_TEST, false);
  auto& depthStencilAttachment = descriptor.depthStencilAttachment;
  if (depthStencilAttachment.texture != nullptr) {
    auto depthStencilTexture =
        static_cast<GLDepthStencilTexture*>(depthStencilAttachment.texture.get());
    gl->bindRenderbuffer(GL_RENDERBUFFER, depthStencilTexture->renderBufferID());
    gl->framebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                depthStencilTexture->renderBufferID());
#ifndef TGFX_BUILD_FOR_WEB
    if (gl->checkFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
      LOGE("GLCommandEncoder::beginRenderPass() depthStencil attachment can not be attached!");
      return false;
    }
#endif
    if (depthStencilAttachment.loadAction == LoadAction::Clear) {
      bool hasScissor = depthStencilAttachment.clearScissor.has_value() &&
                        !depthStencilAttachment.clearScissor->isEmpty();
      if (hasScissor) {
        auto& s = *depthStencilAttachment.clearScissor;
        state->setScissorRect(static_cast<int>(s.left), static_cast<int>(s.top),
                              static_cast<int>(s.width()), static_cast<int>(s.height()));
        state->setEnabled(GL_SCISSOR_TEST, true);
      }
      gl->clearDepthf(depthStencilAttachment.depthClearValue);
      gl->clearStencil(static_cast<int>(depthStencilAttachment.stencilClearValue));
      gl->clear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
      if (hasScissor) {
        state->setEnabled(GL_SCISSOR_TEST, false);
      }
    }
  }
  auto& colorAttachment = descriptor.colorAttachments[0];
  auto renderTexture = static_cast<GLTexture*>(colorAttachment.texture.get());
  // Set the viewport to cover the entire color attachment by default.
  state->setViewport(0, 0, renderTexture->width(), renderTexture->height());
  if (colorAttachment.resolveTexture && _gpu->caps()->multisampleDisableSupport) {
    state->setEnabled(GL_MULTISAMPLE, true);
  }
  if (colorAttachment.loadAction == LoadAction::Clear) {
    state->setClearColor(colorAttachment.clearValue);
    gl->clear(GL_COLOR_BUFFER_BIT);
  }
  return true;
}

void GLRenderPass::setViewport(int x, int y, int width, int height) {
  auto state = _gpu->state();
  state->setViewport(x, y, width, height);
}

void GLRenderPass::setScissorRect(int x, int y, int width, int height) {
  auto texture = descriptor.colorAttachments[0].texture;
  auto state = _gpu->state();
  if (x == 0 && y == 0 && width == texture->width() && height == texture->height()) {
    state->setEnabled(GL_SCISSOR_TEST, false);
  } else {
    state->setEnabled(GL_SCISSOR_TEST, true);
    state->setScissorRect(x, y, width, height);
  }
}

void GLRenderPass::setPipeline(std::shared_ptr<RenderPipeline> pipeline) {
  if (renderPipeline == pipeline) {
    return;
  }
  // Texture units and the vertex array belong to the pipeline.
  texturesDirty = !textures.empty();
  for (auto& entry : textures) {
    entry.dirty = true;
  }
  vertexBuffersDirty = !vertexBuffers.empty();
  indexBufferDirty = indexBuffer != nullptr;
  renderPipeline = std::static_pointer_cast<GLRenderPipeline>(pipeline);
  if (renderPipeline != nullptr) {
    auto pipelineSampleCount = renderPipeline->multisampleCount();
    auto textureSampleCount = descriptor.colorAttachments[0].texture->sampleCount();
    if (pipelineSampleCount != textureSampleCount) {
      LOGE(
          "GLRenderPass::setPipeline() The pipeline's multisample count (%d) does not match the "
          "render target's sample count (%d). Please ensure the RenderPipelineDescriptor's "
          "multisample.count is set to match the target texture's sample count.",
          pipelineSampleCount, textureSampleCount);
    }
    DEBUG_ASSERT(pipelineSampleCount == textureSampleCount);
    auto& attachment = descriptor.depthStencilAttachment;
    renderPipeline->activate(_gpu, attachment.depthReadOnly, attachment.stencilReadOnly,
                             stencilReference);
  }
}

void GLRenderPass::setUniformBuffer(unsigned binding, std::shared_ptr<GPUBuffer> buffer,
                                    size_t offset, size_t size) {
  if (buffer != nullptr && !(buffer->usage() & GPUBufferUsage::UNIFORM)) {
    LOGE("GLRenderPass::setUniformBuffer(), buffer usage is not UNIFORM!");
    return;
  }
  pendingUniformBuffers.push_back(
      {binding, std::static_pointer_cast<GLBuffer>(buffer), offset, size});
}

void GLRenderPass::setTexture(unsigned binding, std::shared_ptr<Texture> texture,
                              std::shared_ptr<Sampler> sampler) {
  if (texture == nullptr) {
    LOGE("GLRenderPass::setTexture() texture is null!");
    return;
  }
  texturesDirty = true;
  GLTextureBinding entry = {binding, std::static_pointer_cast<GLTexture>(texture),
                            std::static_pointer_cast<GLSampler>(sampler)};
  for (auto& slot : textures) {
    if (slot.binding == binding) {
      slot = std::move(entry);
      return;
    }
  }
  textures.push_back(std::move(entry));
}

void GLRenderPass::setVertexBuffer(unsigned slot, std::shared_ptr<GPUBuffer> buffer,
                                   size_t offset) {
  if (buffer == nullptr) {
    return;
  }
  if (!(buffer->usage() & GPUBufferUsage::VERTEX)) {
    LOGE("GLRenderPass::setVertexBuffer(), buffer usage is not VERTEX!");
    return;
  }
  vertexBuffersDirty = true;
  GLVertexBinding entry = {slot, std::static_pointer_cast<GLBuffer>(buffer), offset};
  for (auto& vertex : vertexBuffers) {
    if (vertex.slot == slot) {
      vertex = std::move(entry);
      return;
    }
  }
  vertexBuffers.push_back(std::move(entry));
}

void GLRenderPass::setIndexBuffer(std::shared_ptr<GPUBuffer> buffer, IndexFormat format) {
  if (buffer == nullptr) {
    auto gl = _gpu->functions();
    indexBuffer = nullptr;
    indexBufferDirty = false;
    gl->bindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return;
  }
  if (!(buffer->usage() & GPUBufferUsage::INDEX)) {
    LOGE("GLRenderPass::setIndexBuffer(), buffer usage is not INDEX!");
    return;
  }
  indexBuffer = std::static_pointer_cast<GLBuffer>(buffer);
  indexBufferDirty = true;
  indexFormat = format;
}

void GLRenderPass::setStencilReference(uint32_t reference) {
  if (reference == stencilReference) {
    return;
  }
  if (renderPipeline != nullptr) {
    renderPipeline->setStencilReference(_gpu, reference);
  }
  stencilReference = reference;
}

void GLRenderPass::onEnd() {
  auto gl = _gpu->functions();
  auto state = _gpu->state();
  auto& colorAttachment = descriptor.colorAttachments[0];
  if (colorAttachment.resolveTexture) {
    auto renderTexture = static_cast<GLTexture*>(colorAttachment.texture.get());
    auto sampleTexture = static_cast<GLTexture*>(colorAttachment.resolveTexture.get());
    DEBUG_ASSERT(renderTexture != sampleTexture);
    state->bindFramebuffer(renderTexture, FrameBufferTarget::Read);
    state->bindFramebuffer(sampleTexture, FrameBufferTarget::Draw);
    // MSAA resolve may be affected by the scissor test, so disable it here.
    state->setEnabled(GL_SCISSOR_TEST, false);
    gl->blitFramebuffer(0, 0, renderTexture->width(), renderTexture->height(), 0, 0,
                        sampleTexture->width(), sampleTexture->height(), GL_COLOR_BUFFER_BIT,
                        GL_NEAREST);
  }
  auto& depthStencilAttachment = descriptor.depthStencilAttachment;
  if (depthStencilAttachment.texture != nullptr) {
    auto renderTexture = static_cast<GLTexture*>(colorAttachment.texture.get());
    state->bindFramebuffer(renderTexture);
    gl->framebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
  }
}

static constexpr unsigned PrimitiveTypes[] = {GL_TRIANGLES, GL_TRIANGLE_STRIP};

void GLRenderPass::draw(PrimitiveType primitiveType, uint32_t vertexCount, uint32_t instanceCount,
                        uint32_t firstVertex, uint32_t firstInstance) {
  if (!flushPendingBindings()) {
    return;
  }
  // Requires OpenGL 4.2+ or ES 3.2+, not implemented in the OpenGL backend.
  DEBUG_ASSERT(firstInstance == 0);
  (void)firstInstance;
  auto gl = _gpu->functions();
  if (instanceCount <= 1) {
    gl->drawArrays(PrimitiveTypes[static_cast<int>(primitiveType)], static_cast<int>(firstVertex),
                   static_cast<int>(vertexCount));
  } else {
    gl->drawArraysInstanced(PrimitiveTypes[static_cast<int>(primitiveType)],
                            static_cast<int>(firstVertex), static_cast<int>(vertexCount),
                            static_cast<int>(instanceCount));
  }
}

void GLRenderPass::drawIndexed(PrimitiveType primitiveType, uint32_t indexCount,
                               uint32_t instanceCount, uint32_t firstIndex, int32_t baseVertex,
                               uint32_t firstInstance) {
  if (!flushPendingBindings()) {
    return;
  }
  // Requires OpenGL 4.2+ or ES 3.2+, not implemented in the OpenGL backend.
  DEBUG_ASSERT(baseVertex == 0);
  DEBUG_ASSERT(firstInstance == 0);
  (void)baseVertex;
  (void)firstInstance;
  auto gl = _gpu->functions();
  unsigned indexType = (indexFormat == IndexFormat::UInt16) ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
  size_t indexSize = (indexFormat == IndexFormat::UInt16) ? sizeof(uint16_t) : sizeof(uint32_t);
  if (instanceCount <= 1) {
    gl->drawElements(PrimitiveTypes[static_cast<int>(primitiveType)], static_cast<int>(indexCount),
                     indexType, reinterpret_cast<void*>(firstIndex * indexSize));
  } else {
    gl->drawElementsInstanced(
        PrimitiveTypes[static_cast<int>(primitiveType)], static_cast<int>(indexCount), indexType,
        reinterpret_cast<void*>(firstIndex * indexSize), static_cast<int>(instanceCount));
  }
}

void GLRenderPass::bindFramebuffer() {
  DEBUG_ASSERT(!descriptor.colorAttachments.empty());
  auto& colorAttachment = descriptor.colorAttachments[0];
  DEBUG_ASSERT(colorAttachment.texture != nullptr);
  auto renderTexture = static_cast<GLTexture*>(colorAttachment.texture.get());
  _gpu->state()->bindFramebuffer(renderTexture);
}

bool GLRenderPass::flushPendingBindings() {
  if (renderPipeline == nullptr) {
    LOGE("GLRenderPass::flushPendingBindings: renderPipeline is null!");
    return false;
  }
  // Rebind the framebuffer in case it was changed externally.
  bindFramebuffer();
  // Creating another pipeline can change the program and VAO.
  auto state = _gpu->state();
  state->bindPipeline(renderPipeline.get());

  if (!pendingUniformBuffers.empty()) {
    for (auto& entry : pendingUniformBuffers) {
      renderPipeline->setUniformBuffer(_gpu, entry.binding, entry.buffer.get(), entry.offset,
                                       entry.size);
    }
    pendingUniformBuffers.clear();
  }

  auto gl = _gpu->functions();
  const bool restore = !textures.empty() && textureBindingVersion != state->textureBindingVersion();
  if (texturesDirty || restore) {
    auto renderTexture = descriptor.colorAttachments[0].texture;
    bool needTextureBarrier = false;
    for (auto& entry : textures) {
      auto unit = renderPipeline->getTextureUnit(entry.binding);
      if (!unit) {
        continue;
      }
      needTextureBarrier |= entry.texture == renderTexture;
      if (!restore && !entry.dirty && !state->supportsSamplerObjects()) {
        continue;
      }
      auto texture = entry.texture.get();
      if (!state->bindTexture(texture, *unit)) {
        return false;
      }
      std::optional<GLSampler> sampler;
      if (entry.sampler) {
        sampler = texture->effectiveSampler(*entry.sampler);
      }
      if (state->supportsSamplerObjects()) {
        if (!state->bindSampler(*unit, sampler ? &*sampler : nullptr)) {
          return false;
        }
      } else if (sampler) {
        // GL 3.2 without ARB_sampler_objects has one set of parameters per texture name.
        for (const auto& other : textures) {
          if (other.binding != entry.binding &&
              other.texture->textureID() == texture->textureID() && other.sampler &&
              renderPipeline->getTextureUnit(other.binding) &&
              other.texture->effectiveSampler(*other.sampler).key() != sampler->key()) {
            LOGE("GLRenderPass: incompatible samplers for the same texture.");
            return false;
          }
        }
        texture->updateSampler(_gpu, *sampler);
      }
      entry.dirty = false;
    }
    samplesColorAttachment = needTextureBarrier;
    textureBindingVersion = state->textureBindingVersion();
    texturesDirty = false;
  }
  // Each draw can write new attachment data even when the bindings stay unchanged.
  if (samplesColorAttachment && _gpu->caps()->features()->textureBarrier) {
    gl->textureBarrier();
  }

  if (vertexBuffersDirty) {
    for (auto& entry : vertexBuffers) {
      renderPipeline->setVertexBuffer(_gpu, entry.slot, entry.buffer.get(), entry.offset);
    }
    vertexBuffersDirty = false;
  }
  if (indexBufferDirty) {
    gl->bindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBuffer->bufferID());
    indexBufferDirty = false;
  }
  return true;
}

}  // namespace tgfx
