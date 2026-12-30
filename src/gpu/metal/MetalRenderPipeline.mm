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

#include "MetalRenderPipeline.h"
#include "MetalGPU.h"
#include "MetalShaderModule.h"
#include "MetalUtil.h"
#include "core/utils/Log.h"
#include "gpu/ShaderBindingContract.h"

namespace tgfx {

static id<MTLFunction> NewFunction(id<MTLLibrary> library, const char* stage,
                                   const uint32_t* sampleMask = nullptr) {
  auto entry = [library newFunctionWithName:@"main0"];
  if (!entry) {
    LOGE("MetalRenderPipeline: missing %s function main0.", stage);
    return nil;
  }
  auto constants = entry.functionConstantsDictionary;
  if (constants.count == 0 && !sampleMask) {
    return entry;
  }
  // Some drivers specialize missing required constants to zero without returning an error.
  // Only the fragment sample mask has a value supplied by the pipeline.
  for (MTLFunctionConstant* constant in constants.allValues) {
    if (constant.required && !(sampleMask && constant.index == SampleMaskFunctionConstantIndex &&
                               constant.type == MTLDataTypeUInt)) {
      LOGE("MetalRenderPipeline: missing required %s constant %s.", stage,
           constant.name.UTF8String);
      [entry release];
      return nil;
    }
  }
  [entry release];

  // Even optional constants require specialization to apply their defaults.
  MTLFunctionConstantValues* constantValues = [[MTLFunctionConstantValues alloc] init];
  if (sampleMask) {
    [constantValues setConstantValue:sampleMask
                                type:MTLDataTypeUInt
                             atIndex:SampleMaskFunctionConstantIndex];
  }
  NSError* error = nil;
  id<MTLFunction> function = [library newFunctionWithName:@"main0"
                                           constantValues:constantValues
                                                    error:&error];
  if (function == nil) {
    LOGE("MetalRenderPipeline: %s specialization failed: %s", stage,
         error ? error.localizedDescription.UTF8String : "unknown error");
  }
  [constantValues release];
  return function;
}

std::shared_ptr<MetalRenderPipeline> MetalRenderPipeline::Make(
    MetalGPU* gpu, const RenderPipelineDescriptor& descriptor) {
  if (!gpu) {
    return nullptr;
  }

  auto pipeline = gpu->makeResource<MetalRenderPipeline>(gpu, descriptor);
  if (pipeline->pipelineState == nil) {
    return nullptr;
  }
  return pipeline;
}

MetalRenderPipeline::MetalRenderPipeline(MetalGPU* gpu,
                                         const RenderPipelineDescriptor& descriptor) {
  auto vertexShader = std::static_pointer_cast<MetalShaderModule>(descriptor.vertex.module);
  auto fragmentShader = std::static_pointer_cast<MetalShaderModule>(descriptor.fragment.module);
  std::string error;
  if (!ResolveUniformSlots(vertexShader.get(), fragmentShader.get(),
                           descriptor.layout.uniformBlocks, uniformSlots, error)) {
    LOGE("MetalRenderPipeline: %s.", error.c_str());
    return;
  }

  // Vertex attributes and vertex uniforms share the same Metal buffer table. Sparse layouts
  // leave holes that a uniform can still use. Fragment uniforms have a separate table.
  const auto& layouts = descriptor.vertex.bufferLayouts;
  if (layouts.size() > VertexBufferIndexStart) {
    LOGE("MetalRenderPipeline: too many vertex buffers.");
    return;
  }
  for (const auto& [binding, mapping] : uniformSlots) {
    if (!mapping.vertexSlot) {
      continue;
    }
    auto slot = *mapping.vertexSlot;
    if (slot > VertexBufferIndexStart) {
      LOGE("MetalRenderPipeline: vertex uniform %u uses invalid buffer %u.", binding, slot);
      return;
    }
    auto index = VertexBufferIndexStart - slot;
    if (index < layouts.size() && !layouts[index].attributes.empty()) {
      LOGE("MetalRenderPipeline: vertex uniform %u and vertex buffer %u both use Metal buffer %u.",
           binding, index, slot);
      return;
    }
  }

  if (!createPipelineState(gpu, descriptor)) {
    return;
  }
  createDepthStencilState(gpu->device(), descriptor);

  // Save cull mode and front face from the primitive descriptor.
  cullMode = ToMTLCullMode(descriptor.primitive.cullMode);
  frontFace = ToMTLWinding(descriptor.primitive.frontFace);

  // Build texture binding mapping: logical binding -> Metal texture index (from 0).
  // This decouples the caller's binding numbers from the actual Metal texture slots,
  // matching the approach used by the OpenGL backend (GLRenderPipeline::textureUnits).
  unsigned textureUnit = 0;
  for (auto& entry : descriptor.layout.textureSamplers) {
    textureUnits[entry.binding] = {textureUnit++, entry.visibility};
  }
}

void MetalRenderPipeline::addTextureSlots(unsigned first, unsigned count, uint32_t visibility) {
  for (unsigned i = 0; i < count; ++i) {
    auto& slot = textureUnits[first + i];
    slot.index = first + i;
    slot.visibility |= visibility;
  }
}

void MetalRenderPipeline::onRelease(MetalGPU*) {
  if (depthStencilState != nil) {
    [depthStencilState release];
    depthStencilState = nil;
  }
  if (pipelineState != nil) {
    [pipelineState release];
    pipelineState = nil;
  }
}

std::optional<MetalRenderPipeline::TextureSlot> MetalRenderPipeline::getTextureSlot(
    unsigned binding) const {
  auto result = textureUnits.find(binding);
  if (result != textureUnits.end()) {
    return result->second;
  }
  return std::nullopt;
}

const UniformSlotMapping* MetalRenderPipeline::getUniformSlots(unsigned binding) const {
  auto result = uniformSlots.find(binding);
  return result != uniformSlots.end() ? &result->second : nullptr;
}

bool MetalRenderPipeline::createPipelineState(MetalGPU* gpu,
                                              const RenderPipelineDescriptor& descriptor) {
  auto device = gpu->device();
  // Create Metal render pipeline descriptor
  MTLRenderPipelineDescriptor* metalDescriptor = [[MTLRenderPipelineDescriptor alloc] init];

  // Create vertex function from library
  if (descriptor.vertex.module) {
    auto vertexShader = std::static_pointer_cast<MetalShaderModule>(descriptor.vertex.module);
    metalDescriptor.vertexFunction = NewFunction(vertexShader->metalLibrary(), "vertex");
  }

  // Create fragment function from library, with the sample mask as a function constant.
  if (descriptor.fragment.module) {
    auto fragmentShader = std::static_pointer_cast<MetalShaderModule>(descriptor.fragment.module);
    const bool writesSampleMask = fragmentShader->hasSampleMaskOutput();
    if (descriptor.multisample.mask != 0xFFFFFFFF && !writesSampleMask) {
      // Metal has no fixed-function per-pipeline mask: the value only reaches a shader that
      // declares the coverage output, so a module without one cannot honor it. Fail loudly
      // instead of silently drawing with every sample enabled.
      LOGE("Metal pipeline creation error: the fragment shader has no [[sample_mask]] output for "
           "a non-default sample mask");
      [metalDescriptor.vertexFunction release];
      [metalDescriptor release];
      return false;
    }
    metalDescriptor.fragmentFunction =
        NewFunction(fragmentShader->metalLibrary(), "fragment",
                    writesSampleMask ? &descriptor.multisample.mask : nullptr);
  }

  if (metalDescriptor.vertexFunction == nil || metalDescriptor.fragmentFunction == nil) {
    LOGE("Metal pipeline creation error: vertex or fragment function is nil");
    [metalDescriptor.vertexFunction release];
    [metalDescriptor.fragmentFunction release];
    [metalDescriptor release];
    return false;
  }

  if (!configureVertexDescriptor(metalDescriptor, descriptor)) {
    [metalDescriptor.vertexFunction release];
    [metalDescriptor.fragmentFunction release];
    [metalDescriptor release];
    return false;
  }

  // Apply multisample settings
  if (descriptor.multisample.count > 1) {
    metalDescriptor.rasterSampleCount = static_cast<NSUInteger>(descriptor.multisample.count);
  }
  metalDescriptor.alphaToCoverageEnabled = descriptor.multisample.alphaToCoverageEnabled;

  configureColorAttachments(metalDescriptor, gpu, descriptor);

  // Configure depth-stencil attachment pixel format
  if (descriptor.depthStencil.format != PixelFormat::Unknown) {
    MTLPixelFormat dsFormat = gpu->getMTLPixelFormat(descriptor.depthStencil.format);
    metalDescriptor.depthAttachmentPixelFormat = dsFormat;
    metalDescriptor.stencilAttachmentPixelFormat = dsFormat;
  }

  // Create pipeline state
  NSError* error = nil;
  if (descriptor.layout.textureSamplers.empty()) {
    // With no layout, only bind the hard-coded slots used by this pipeline. Pending bindings
    // from a previous draw need not be valid Metal indices for this shader.
    MTLRenderPipelineReflection* reflection = nil;
    pipelineState = [device newRenderPipelineStateWithDescriptor:metalDescriptor
                                                         options:MTLPipelineOptionBindingInfo
                                                      reflection:&reflection
                                                           error:&error];
    if (@available(macOS 13.0, iOS 16.0, *)) {
      for (id<MTLBinding> binding in reflection.vertexBindings) {
        if (binding.type == MTLBindingTypeTexture && binding.used) {
          auto texture = (id<MTLTextureBinding>)binding;
          addTextureSlots(static_cast<unsigned>(texture.index),
                          static_cast<unsigned>(texture.arrayLength), ShaderVisibility::Vertex);
        }
      }
      for (id<MTLBinding> binding in reflection.fragmentBindings) {
        if (binding.type == MTLBindingTypeTexture && binding.used) {
          auto texture = (id<MTLTextureBinding>)binding;
          addTextureSlots(static_cast<unsigned>(texture.index),
                          static_cast<unsigned>(texture.arrayLength), ShaderVisibility::Fragment);
        }
      }
    } else {
      for (MTLArgument* argument in reflection.vertexArguments) {
        if (argument.type == MTLArgumentTypeTexture && argument.active) {
          addTextureSlots(static_cast<unsigned>(argument.index),
                          static_cast<unsigned>(argument.arrayLength), ShaderVisibility::Vertex);
        }
      }
      for (MTLArgument* argument in reflection.fragmentArguments) {
        if (argument.type == MTLArgumentTypeTexture && argument.active) {
          addTextureSlots(static_cast<unsigned>(argument.index),
                          static_cast<unsigned>(argument.arrayLength), ShaderVisibility::Fragment);
        }
      }
    }
  } else {
    pipelineState = [device newRenderPipelineStateWithDescriptor:metalDescriptor error:&error];
  }
  // Release temporary functions - the pipeline state retains them internally
  [metalDescriptor.vertexFunction release];
  [metalDescriptor.fragmentFunction release];
  [metalDescriptor release];

  if (!pipelineState) {
    if (error) {
      LOGE("Metal pipeline creation error: %s", error.localizedDescription.UTF8String);
    }
    return false;
  }

  return true;
}

bool MetalRenderPipeline::configureVertexDescriptor(MTLRenderPipelineDescriptor* metalDescriptor,
                                                    const RenderPipelineDescriptor& descriptor) {
  if (descriptor.vertex.bufferLayouts.empty()) {
    return true;
  }
  MTLVertexDescriptor* vertexDescriptor = [[MTLVertexDescriptor alloc] init];

  NSUInteger globalAttributeIndex = 0;
  for (size_t bufferIndex = 0; bufferIndex < descriptor.vertex.bufferLayouts.size();
       ++bufferIndex) {
    const auto& layout = descriptor.vertex.bufferLayouts[bufferIndex];

    if (layout.attributes.empty()) {
      continue;
    }

    // Vertex buffers use high Metal buffer indices (30, 29, ...) to avoid conflict with
    // uniform buffers at low indices (0, 1, ...).
    auto metalBufferIndex = VertexBufferIndexStart - bufferIndex;

    // Set buffer layout
    vertexDescriptor.layouts[metalBufferIndex].stride = layout.stride;
    vertexDescriptor.layouts[metalBufferIndex].stepFunction =
        (layout.stepMode == VertexStepMode::Vertex) ? MTLVertexStepFunctionPerVertex
                                                    : MTLVertexStepFunctionPerInstance;
    vertexDescriptor.layouts[metalBufferIndex].stepRate = 1;

    // Set vertex attributes with globally unique indices across all buffer layouts. An explicit
    // location list (the precompiled path) binds each attribute to the slot the shader declares;
    // holes in it are fine — the descriptor only has to cover the slots the shader reads.
    size_t currentOffset = 0;
    for (size_t attrIndex = 0; attrIndex < layout.attributes.size(); ++attrIndex) {
      const auto& attribute = layout.attributes[attrIndex];
      NSUInteger attributeSlot =
          layout.shaderLocations.empty() ? globalAttributeIndex : layout.shaderLocations[attrIndex];
      if (attributeSlot < MaxVertexAttributes) {
        vertexDescriptor.attributes[attributeSlot].format = ToMTLVertexFormat(attribute.format());
        vertexDescriptor.attributes[attributeSlot].offset = currentOffset;
        vertexDescriptor.attributes[attributeSlot].bufferIndex = metalBufferIndex;
      } else {
        // The other backends let the driver reject an out-of-range slot; Metal would drop the
        // attribute and render wrong pixels without a word.
        LOGE("MetalRenderPipeline: the attribute slot %u exceeds the %u Metal vertex attributes",
             static_cast<unsigned>(attributeSlot), MaxVertexAttributes);
        [vertexDescriptor release];
        return false;
      }
      currentOffset += attribute.size();
      globalAttributeIndex++;
    }
  }

  metalDescriptor.vertexDescriptor = vertexDescriptor;
  [vertexDescriptor release];
  return true;
}

void MetalRenderPipeline::configureColorAttachments(MTLRenderPipelineDescriptor* metalDescriptor,
                                                    MetalGPU* gpu,
                                                    const RenderPipelineDescriptor& descriptor) {
  for (size_t i = 0; i < descriptor.fragment.colorAttachments.size(); ++i) {
    const auto& colorAttachment = descriptor.fragment.colorAttachments[i];

    MTLPixelFormat pixelFormat = gpu->getMTLPixelFormat(colorAttachment.format);
    metalDescriptor.colorAttachments[i].pixelFormat = pixelFormat;

    // Configure blending
    if (colorAttachment.blendEnable) {
      metalDescriptor.colorAttachments[i].blendingEnabled = YES;
      metalDescriptor.colorAttachments[i].sourceRGBBlendFactor =
          ToMTLBlendFactor(colorAttachment.srcColorBlendFactor);
      metalDescriptor.colorAttachments[i].destinationRGBBlendFactor =
          ToMTLBlendFactor(colorAttachment.dstColorBlendFactor);
      metalDescriptor.colorAttachments[i].rgbBlendOperation =
          ToMTLBlendOperation(colorAttachment.colorBlendOp);
      metalDescriptor.colorAttachments[i].sourceAlphaBlendFactor =
          ToMTLBlendFactor(colorAttachment.srcAlphaBlendFactor);
      metalDescriptor.colorAttachments[i].destinationAlphaBlendFactor =
          ToMTLBlendFactor(colorAttachment.dstAlphaBlendFactor);
      metalDescriptor.colorAttachments[i].alphaBlendOperation =
          ToMTLBlendOperation(colorAttachment.alphaBlendOp);
    }

    // Configure write mask
    MTLColorWriteMask writeMask = MTLColorWriteMaskNone;
    if (colorAttachment.colorWriteMask & ColorWriteMask::RED) writeMask |= MTLColorWriteMaskRed;
    if (colorAttachment.colorWriteMask & ColorWriteMask::GREEN) writeMask |= MTLColorWriteMaskGreen;
    if (colorAttachment.colorWriteMask & ColorWriteMask::BLUE) writeMask |= MTLColorWriteMaskBlue;
    if (colorAttachment.colorWriteMask & ColorWriteMask::ALPHA) writeMask |= MTLColorWriteMaskAlpha;
    metalDescriptor.colorAttachments[i].writeMask = writeMask;
  }
}

bool MetalRenderPipeline::createDepthStencilState(id<MTLDevice> device,
                                                  const RenderPipelineDescriptor& descriptor) {
  // Always create a depth stencil state for consistency
  MTLDepthStencilDescriptor* depthStencilDescriptor = [[MTLDepthStencilDescriptor alloc] init];

  // Configure depth test
  depthStencilDescriptor.depthCompareFunction =
      ToMTLCompareFunction(descriptor.depthStencil.depthCompare);
  depthStencilDescriptor.depthWriteEnabled = descriptor.depthStencil.depthWriteEnabled;

  // Configure front face stencil
  MTLStencilDescriptor* frontStencil = [[MTLStencilDescriptor alloc] init];
  frontStencil.stencilCompareFunction =
      ToMTLCompareFunction(descriptor.depthStencil.stencilFront.compare);
  frontStencil.stencilFailureOperation =
      ToMTLStencilOperation(descriptor.depthStencil.stencilFront.failOp);
  frontStencil.depthFailureOperation =
      ToMTLStencilOperation(descriptor.depthStencil.stencilFront.depthFailOp);
  frontStencil.depthStencilPassOperation =
      ToMTLStencilOperation(descriptor.depthStencil.stencilFront.passOp);
  frontStencil.readMask = descriptor.depthStencil.stencilReadMask;
  frontStencil.writeMask = descriptor.depthStencil.stencilWriteMask;

  depthStencilDescriptor.frontFaceStencil = frontStencil;
  [frontStencil release];

  // Back face stencil
  MTLStencilDescriptor* backStencil = [[MTLStencilDescriptor alloc] init];
  backStencil.stencilCompareFunction =
      ToMTLCompareFunction(descriptor.depthStencil.stencilBack.compare);
  backStencil.stencilFailureOperation =
      ToMTLStencilOperation(descriptor.depthStencil.stencilBack.failOp);
  backStencil.depthFailureOperation =
      ToMTLStencilOperation(descriptor.depthStencil.stencilBack.depthFailOp);
  backStencil.depthStencilPassOperation =
      ToMTLStencilOperation(descriptor.depthStencil.stencilBack.passOp);
  backStencil.readMask = descriptor.depthStencil.stencilReadMask;
  backStencil.writeMask = descriptor.depthStencil.stencilWriteMask;

  depthStencilDescriptor.backFaceStencil = backStencil;
  [backStencil release];

  // Create depth stencil state
  depthStencilState = [device newDepthStencilStateWithDescriptor:depthStencilDescriptor];
  [depthStencilDescriptor release];

  return depthStencilState != nil;
}

}  // namespace tgfx
