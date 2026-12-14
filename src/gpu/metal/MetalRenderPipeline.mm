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
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <limits>
#include "MSLPrinter.h"
#include "MetalGPU.h"
#include "MetalShaderModule.h"
#include "MetalUtil.h"
#include "core/utils/Log.h"

namespace tgfx {

// Resolves the fragment function with this pipeline's specialization constants: every
// SpecId-decorated constant of the precompiled fragment became an MSL function constant whose
// index carries the SpecId, and the descriptor's entries key by that id. A constant without a
// matching entry keeps its compiled default (0, the generic form's value), so a partial table
// degrades to the un-specialized behavior rather than a wrong value. The sample mask is one such
// constant: a shader that declares the coverage output declares the constant too, so the value is
// always supplied (an unset one reads as 0 and would discard every fragment).
static id<MTLFunction> NewFragmentFunction(id<MTLLibrary> library,
                                           const RenderPipelineDescriptor& descriptor,
                                           bool writesSampleMask) {
  // Metal resolves a function that declares constants only through the constantValues entry
  // point, even for the generic form: an empty table leaves every constant at its compiled
  // default (0, the un-specialized value), so the generic path and the specialized path share
  // one code route and only the table differs.
  MTLFunctionConstantValues* constantValues = [[MTLFunctionConstantValues alloc] init];
  for (const auto& entry : descriptor.fragment.constants) {
    const char* text = entry.first.c_str();
    if (text[0] == '\0' || !std::isdigit(static_cast<unsigned char>(text[0]))) {
      LOGE("MetalRenderPipeline: specialization constant key '%s' is not a decimal index", text);
      continue;
    }
    errno = 0;
    char* end = nullptr;
    const unsigned long index = std::strtoul(text, &end, 10);
    if (errno == ERANGE || end == nullptr || *end != '\0' ||
        index > std::numeric_limits<uint32_t>::max()) {
      LOGE("MetalRenderPipeline: specialization constant key '%s' is not a decimal index", text);
      continue;
    }
    if (!std::isfinite(entry.second) || entry.second < static_cast<double>(INT_MIN) ||
        entry.second > static_cast<double>(INT_MAX)) {
      LOGE("MetalRenderPipeline: specialization constant '%s' is not a finite int value", text);
      continue;
    }
    int value = static_cast<int>(entry.second);
    [constantValues setConstantValue:&value type:MTLDataTypeInt atIndex:index];
  }
  if (writesSampleMask) {
    uint32_t mask = descriptor.multisample.mask;
    [constantValues setConstantValue:&mask
                                type:MTLDataTypeUInt
                             atIndex:SampleMaskFunctionConstantIndex];
  }
  NSError* error = nil;
  id<MTLFunction> function = [library newFunctionWithName:@"main0"
                                           constantValues:constantValues
                                                    error:&error];
  if (function == nil && error != nil) {
    LOGE("MetalRenderPipeline: specialized function creation failed: %s",
         error.localizedDescription.UTF8String);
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
  createPipelineState(gpu, descriptor);
  createDepthStencilState(gpu->device(), descriptor);

  // Save cull mode and front face from the primitive descriptor.
  cullMode = ToMTLCullMode(descriptor.primitive.cullMode);
  frontFace = ToMTLWinding(descriptor.primitive.frontFace);

  // Build texture binding mapping: logical binding -> Metal texture index (from 0).
  // This decouples the caller's binding numbers from the actual Metal texture slots,
  // matching the approach used by the OpenGL backend (GLRenderPipeline::textureUnits).
  unsigned textureUnit = 0;
  for (auto& entry : descriptor.layout.textureSamplers) {
    textureUnits[entry.binding] = textureUnit++;
  }

  auto vertexShader = std::static_pointer_cast<MetalShaderModule>(descriptor.vertex.module);
  auto fragmentShader = std::static_pointer_cast<MetalShaderModule>(descriptor.fragment.module);
  std::string error;
  if (!ResolveUniformSlots(vertexShader.get(), fragmentShader.get(),
                           descriptor.layout.uniformBlocks, uniformSlots, error)) {
    LOGE("MetalRenderPipeline: %s.", error.c_str());
    // Reject the pipeline: a dangling logical binding must not silently produce a usable pipeline.
    if (pipelineState != nil) {
      [pipelineState release];
      pipelineState = nil;
    }
    return;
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

unsigned MetalRenderPipeline::getTextureIndex(unsigned binding) const {
  auto result = textureUnits.find(binding);
  if (result != textureUnits.end()) {
    return result->second;
  }
  return binding;
}

const UniformSlotMapping* MetalRenderPipeline::getUniformSlots(unsigned binding) const {
  auto result = uniformSlots.find(binding);
  return result != uniformSlots.end() ? &result->second : nullptr;
}

bool MetalRenderPipeline::createPipelineState(MetalGPU* gpu,
                                              const RenderPipelineDescriptor& descriptor) {
  // The explicit location list is indexed per attribute below, so a list that does not cover the
  // attributes would read past its end.
  for (const auto& layout : descriptor.vertex.bufferLayouts) {
    if (!layout.shaderLocations.empty() &&
        layout.shaderLocations.size() != layout.attributes.size()) {
      LOGE("MetalRenderPipeline: shaderLocations (%zu) and attributes (%zu) disagree; the layout "
           "contract requires equal counts when the slot list is set.",
           layout.shaderLocations.size(), layout.attributes.size());
      return false;
    }
  }
  auto device = gpu->device();
  // Create Metal render pipeline descriptor
  MTLRenderPipelineDescriptor* metalDescriptor = [[MTLRenderPipelineDescriptor alloc] init];

  // Create vertex function from library
  if (descriptor.vertex.module) {
    auto vertexShader = std::static_pointer_cast<MetalShaderModule>(descriptor.vertex.module);
    metalDescriptor.vertexFunction = [vertexShader->metalLibrary() newFunctionWithName:@"main0"];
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
        NewFragmentFunction(fragmentShader->metalLibrary(), descriptor, writesSampleMask);
  }

  if (metalDescriptor.vertexFunction == nil || metalDescriptor.fragmentFunction == nil) {
    LOGE("Metal pipeline creation error: vertex or fragment function is nil");
    [metalDescriptor.vertexFunction release];
    [metalDescriptor.fragmentFunction release];
    [metalDescriptor release];
    return false;
  }

  configureVertexDescriptor(metalDescriptor, descriptor);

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
  pipelineState = [device newRenderPipelineStateWithDescriptor:metalDescriptor error:&error];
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

void MetalRenderPipeline::configureVertexDescriptor(MTLRenderPipelineDescriptor* metalDescriptor,
                                                    const RenderPipelineDescriptor& descriptor) {
  if (descriptor.vertex.bufferLayouts.empty()) {
    return;
  }
  DEBUG_ASSERT(descriptor.vertex.bufferLayouts.size() <= VertexBufferIndexStart);
  MTLVertexDescriptor* vertexDescriptor = [[MTLVertexDescriptor alloc] init];

  NSUInteger globalAttributeIndex = 0;
  for (size_t bufferIndex = 0; bufferIndex < descriptor.vertex.bufferLayouts.size();
       ++bufferIndex) {
    const auto& layout = descriptor.vertex.bufferLayouts[bufferIndex];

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
      }
      currentOffset += attribute.size();
      globalAttributeIndex++;
    }
  }

  metalDescriptor.vertexDescriptor = vertexDescriptor;
  [vertexDescriptor release];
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
