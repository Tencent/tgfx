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

#include <Metal/Metal.h>
#include "core/utils/Log.h"
#include "gpu/metal/MetalBuffer.h"
#include "gpu/metal/MetalGPU.h"
#include "gpu/metal/MetalRenderPass.h"
#include "gpu/metal/MetalRenderPipeline.h"
#include "gpu/metal/MetalShaderModule.h"
#include "gpu/metal/MetalTexture.h"
#include "tgfx/gpu/CommandEncoder.h"
#include "utils/TestUtils.h"

namespace tgfx {

// Simple MSL shader that renders a solid color triangle
static const char* vertexShaderMSL = R"(
#include <metal_stdlib>
using namespace metal;

struct VertexIn {
    float2 position [[attribute(0)]];
};

struct VertexOut {
    float4 position [[position]];
};

vertex VertexOut vertex_main(VertexIn in [[stage_in]]) {
    VertexOut out;
    out.position = float4(in.position, 0.0, 1.0);
    return out;
}
)";

static const char* fragmentShaderMSL = R"(
#include <metal_stdlib>
using namespace metal;

struct VertexOut {
    float4 position [[position]];
};

fragment float4 fragment_main(VertexOut in [[stage_in]]) {
    return float4(1.0, 0.0, 0.0, 1.0);  // Red color
}
)";

// Helper class to create MetalShaderModule directly with MSL code
class TestMetalShaderModule : public ShaderModule {
 public:
  static std::shared_ptr<TestMetalShaderModule> Make(MetalGPU* gpu, const std::string& mslCode,
                                                     bool isVertex) {
    if (!gpu) {
      return nullptr;
    }

    NSString* source = [NSString stringWithUTF8String:mslCode.c_str()];
    NSError* error = nil;
    id<MTLLibrary> library = [gpu->device() newLibraryWithSource:source options:nil error:&error];

    if (!library) {
      if (error) {
        LOGE("Metal shader compilation error: %s", error.localizedDescription.UTF8String);
      }
      return nullptr;
    }

    id<MTLFunction> function = nil;
    if (isVertex) {
      function = [library newFunctionWithName:@"vertex_main"];
    } else {
      function = [library newFunctionWithName:@"fragment_main"];
    }

    if (!function) {
      LOGE("Failed to find shader function");
      [library release];
      return nullptr;
    }

    return std::make_shared<TestMetalShaderModule>(library, function, isVertex);
  }

  id<MTLLibrary> metalLibrary() const {
    return library;
  }

  id<MTLFunction> vertexFunction() const {
    return isVertexShader ? function : nil;
  }

  id<MTLFunction> fragmentFunction() const {
    return isVertexShader ? nil : function;
  }

  TestMetalShaderModule(id<MTLLibrary> lib, id<MTLFunction> func, bool isVertex)
      : library(lib), function(func), isVertexShader(isVertex) {
  }

  ~TestMetalShaderModule() override {
    if (function != nil) {
      [function release];
    }
    if (library != nil) {
      [library release];
    }
  }

 private:
  id<MTLLibrary> library = nil;
  id<MTLFunction> function = nil;
  bool isVertexShader = true;
};

// Helper to create render pipeline directly with Metal
static id<MTLRenderPipelineState> CreateTestPipeline(
    MetalGPU* gpu, std::shared_ptr<TestMetalShaderModule> vertexModule,
    std::shared_ptr<TestMetalShaderModule> fragmentModule, MTLPixelFormat pixelFormat) {
  MTLRenderPipelineDescriptor* descriptor = [[MTLRenderPipelineDescriptor alloc] init];
  descriptor.vertexFunction = vertexModule->vertexFunction();
  descriptor.fragmentFunction = fragmentModule->fragmentFunction();
  descriptor.colorAttachments[0].pixelFormat = pixelFormat;

  // Configure vertex descriptor
  MTLVertexDescriptor* vertexDescriptor = [[MTLVertexDescriptor alloc] init];
  vertexDescriptor.attributes[0].format = MTLVertexFormatFloat2;
  vertexDescriptor.attributes[0].offset = 0;
  vertexDescriptor.attributes[0].bufferIndex = 0;
  vertexDescriptor.layouts[0].stride = sizeof(float) * 2;
  vertexDescriptor.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
  descriptor.vertexDescriptor = vertexDescriptor;
  [vertexDescriptor release];

  NSError* error = nil;
  id<MTLRenderPipelineState> pipelineState =
      [gpu->device() newRenderPipelineStateWithDescriptor:descriptor error:&error];
  [descriptor release];

  if (!pipelineState) {
    if (error) {
      LOGE("Pipeline creation error: %s", error.localizedDescription.UTF8String);
    }
    return nil;
  }

  return pipelineState;
}

static std::shared_ptr<ShaderModule> MakeTestModule(GPU* gpu, ShaderStage stage,
                                                    const char* source) {
  ShaderModuleDescriptor desc = {};
  desc.stage = stage;
  desc.format = ShaderCodeFormat::MSL;
  desc.code = source;
  return gpu->createShaderModule(desc);
}

TGFX_TEST(MetalRenderPassTest, EmptyLayoutIgnoresPreviousTextureBinding) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  RenderPipelineDescriptor desc = {};
  desc.vertex.module = MakeTestModule(gpu, ShaderStage::Vertex, R"(
#include <metal_stdlib>
using namespace metal;
vertex float4 main0(uint i [[vertex_id]]) {
    return float4(i == 1 ? 3.f : -1.f, i == 2 ? 3.f : -1.f, 0, 1);
}
)");
  desc.fragment.module = MakeTestModule(gpu, ShaderStage::Fragment, R"(
#include <metal_stdlib>
using namespace metal;
fragment float4 main0(texture2d<float> tex [[texture(0)]], sampler s [[sampler(0)]]) {
    return tex.sample(s, float2(0.5f));
}
)");
  desc.fragment.colorAttachments.emplace_back();
  constexpr unsigned binding = 64;
  desc.layout.textureSamplers.emplace_back("tex", binding, ShaderVisibility::Fragment);
  auto textured = std::static_pointer_cast<MetalRenderPipeline>(gpu->createRenderPipeline(desc));
  ASSERT_NE(textured, nullptr);
  auto slot = textured->getTextureSlot(binding);
  ASSERT_TRUE(slot.has_value());
  EXPECT_EQ(slot->index, 0u);

  desc.layout.textureSamplers.clear();
  auto hardcoded = std::static_pointer_cast<MetalRenderPipeline>(gpu->createRenderPipeline(desc));
  ASSERT_NE(hardcoded, nullptr);
  auto rawSlot = hardcoded->getTextureSlot(0);
  ASSERT_TRUE(rawSlot.has_value());
  EXPECT_EQ(rawSlot->visibility, ShaderVisibility::Fragment);
  EXPECT_FALSE(hardcoded->getTextureSlot(binding).has_value());
  desc.fragment.module = MakeTestModule(gpu, ShaderStage::Fragment, R"(
#include <metal_stdlib>
using namespace metal;
fragment float4 main0() { return float4(1); }
)");
  auto solid = std::static_pointer_cast<MetalRenderPipeline>(gpu->createRenderPipeline(desc));
  ASSERT_NE(solid, nullptr);
  ASSERT_FALSE(solid->getTextureSlot(binding).has_value());

  auto output = gpu->createTexture(
      TextureDescriptor(4, 4, PixelFormat::RGBA_8888, false, 1, TextureUsage::RENDER_ATTACHMENT));
  auto texture = gpu->createTexture(TextureDescriptor(1, 1, PixelFormat::RGBA_8888));
  auto sampler = gpu->createSampler({});
  auto blue = gpu->createTexture(TextureDescriptor(1, 1, PixelFormat::RGBA_8888));
  auto readback = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  ASSERT_TRUE(output && texture && sampler && blue && readback);
  const uint8_t redPixel[] = {255, 0, 0, 255};
  const uint8_t bluePixel[] = {0, 0, 255, 255};
  gpu->queue()->writeTexture(texture, Rect::MakeWH(1, 1), redPixel, 4);
  gpu->queue()->writeTexture(blue, Rect::MakeWH(1, 1), bluePixel, 4);
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto pass =
      encoder->beginRenderPass(RenderPassDescriptor(output, LoadAction::Clear, StoreAction::Store));
  ASSERT_NE(pass, nullptr);
  pass->setPipeline(textured);
  pass->setScissorRect(0, 0, 1, 1);
  pass->setTexture(binding, texture, sampler);
  pass->draw(PrimitiveType::Triangles, 3);
  pass->setPipeline(solid);
  pass->setScissorRect(1, 0, 1, 1);
  pass->draw(PrimitiveType::Triangles, 3);
  pass->setPipeline(hardcoded);
  pass->setScissorRect(2, 0, 1, 1);
  pass->setTexture(0, blue, sampler);
  pass->draw(PrimitiveType::Triangles, 3);
  pass->setPipeline(textured);
  pass->setScissorRect(3, 0, 1, 1);
  pass->draw(PrimitiveType::Triangles, 3);
  pass->end();
  encoder->copyTextureToBuffer(output, Rect::MakeWH(4, 1), readback, 0, 256);
  ASSERT_EQ(gpu->queue()->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
  gpu->queue()->waitUntilCompleted();
  auto pixels = readback->map(0, 16);
  ASSERT_NE(pixels, nullptr);
  const uint8_t expected[] = {255, 0, 0, 255, 255, 255, 255, 255, 0, 0, 255, 255, 255, 0, 0, 255};
  EXPECT_EQ(memcmp(pixels, expected, sizeof(expected)), 0);
  readback->unmap();
}

TGFX_TEST(MetalRenderPassTest, BasicTriangle) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }

  auto gpu = static_cast<MetalGPU*>(context->gpu());
  ASSERT_TRUE(gpu != nullptr);

  // Create shaders
  auto vertexModule = TestMetalShaderModule::Make(gpu, vertexShaderMSL, true);
  ASSERT_TRUE(vertexModule != nullptr);

  auto fragmentModule = TestMetalShaderModule::Make(gpu, fragmentShaderMSL, false);
  ASSERT_TRUE(fragmentModule != nullptr);

  // Create render target texture
  int width = 200;
  int height = 200;
  TextureDescriptor textureDesc = {};
  textureDesc.width = width;
  textureDesc.height = height;
  textureDesc.format = PixelFormat::RGBA_8888;
  textureDesc.usage = TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING;

  auto renderTarget = gpu->createTexture(textureDesc);
  ASSERT_TRUE(renderTarget != nullptr);

  // Create vertex buffer with a triangle
  // NDC coordinates: top-center, bottom-left, bottom-right
  float vertices[] = {
      0.0f,  0.5f,   // top center
      -0.5f, -0.5f,  // bottom left
      0.5f,  -0.5f   // bottom right
  };

  auto vertexBuffer = gpu->createBuffer(sizeof(vertices), GPUBufferUsage::VERTEX);
  ASSERT_TRUE(vertexBuffer != nullptr);

  void* bufferData = vertexBuffer->map();
  ASSERT_TRUE(bufferData != nullptr);
  memcpy(bufferData, vertices, sizeof(vertices));
  vertexBuffer->unmap();

  // Create pipeline
  auto metalTexture = std::static_pointer_cast<MetalTexture>(renderTarget);
  auto pipelineState = CreateTestPipeline(gpu, vertexModule, fragmentModule,
                                          metalTexture->metalTexture().pixelFormat);
  ASSERT_TRUE(pipelineState != nil);

  // Create command encoder and render pass
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);

  RenderPassDescriptor renderPassDesc(renderTarget, LoadAction::Clear, StoreAction::Store,
                                      Color::White().premultiply());

  auto renderPass = commandEncoder->beginRenderPass(renderPassDesc);
  ASSERT_TRUE(renderPass != nullptr);

  // Get the Metal render pass to set pipeline and draw
  auto metalRenderPass = std::static_pointer_cast<MetalRenderPass>(renderPass);
  auto encoder = metalRenderPass->metalRenderCommandEncoder();
  ASSERT_TRUE(encoder != nil);

  // Set viewport
  MTLViewport viewport = {};
  viewport.originX = 0;
  viewport.originY = 0;
  viewport.width = width;
  viewport.height = height;
  viewport.znear = 0.0;
  viewport.zfar = 1.0;
  [encoder setViewport:viewport];

  // Set pipeline and draw
  [encoder setRenderPipelineState:pipelineState];

  auto metalBuffer = std::static_pointer_cast<MetalBuffer>(vertexBuffer);
  [encoder setVertexBuffer:metalBuffer->metalBuffer() offset:0 atIndex:0];
  [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];

  renderPass->end();

  // Finish and submit
  auto commandBuffer = commandEncoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);

  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();
  [pipelineState release];

  // For now, just verify the test runs without crash
  // Full pixel comparison would require readback implementation
  SUCCEED();
}

TGFX_TEST(MetalRenderPassTest, ClearOnly) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }

  auto gpu = static_cast<MetalGPU*>(context->gpu());
  ASSERT_TRUE(gpu != nullptr);

  // Create render target texture
  int width = 100;
  int height = 100;
  TextureDescriptor textureDesc = {};
  textureDesc.width = width;
  textureDesc.height = height;
  textureDesc.format = PixelFormat::RGBA_8888;
  textureDesc.usage = TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING;

  auto renderTarget = gpu->createTexture(textureDesc);
  ASSERT_TRUE(renderTarget != nullptr);

  // Create command encoder
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);

  // Create render pass that just clears to red
  RenderPassDescriptor renderPassDesc(renderTarget, LoadAction::Clear, StoreAction::Store,
                                      Color::Red().premultiply());

  auto renderPass = commandEncoder->beginRenderPass(renderPassDesc);
  ASSERT_TRUE(renderPass != nullptr);

  // Just end the pass (clear only)
  renderPass->end();

  // Finish and submit
  auto commandBuffer = commandEncoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);

  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  SUCCEED();
}

}  // namespace tgfx
