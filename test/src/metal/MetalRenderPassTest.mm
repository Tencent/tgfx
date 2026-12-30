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
#include <array>
#include <string>
#include <vector>
#include "core/utils/Log.h"
#include "gpu/metal/MetalBuffer.h"
#include "gpu/metal/MetalGPU.h"
#include "gpu/metal/MetalRenderPass.h"
#include "gpu/metal/MetalRenderPipeline.h"
#include "gpu/metal/MetalShaderModule.h"
#include "gpu/metal/MetalTexture.h"
#include "tgfx/gpu/CommandEncoder.h"
#include "utils/TestUtils.h"

@interface MetalBindingRecordingEncoder : NSObject {
 @public
  NSUInteger vertexBufferBindCount;
  NSUInteger vertexBufferOffsetCount;
  NSUInteger fragmentBufferBindCount;
  NSUInteger fragmentBufferOffsetCount;
  NSUInteger vertexTextureBindCount;
  NSUInteger vertexSamplerBindCount;
  NSUInteger fragmentTextureBindCount;
  NSUInteger fragmentSamplerBindCount;
  NSUInteger drawCount;
  NSUInteger drawIndexedCount;
  id<MTLBuffer> vertexBuffers[31];
  NSUInteger vertexOffsets[31];
  id<MTLBuffer> fragmentBuffers[31];
  NSUInteger fragmentOffsets[31];
  id<MTLTexture> fragmentTextures[32];
  id<MTLSamplerState> fragmentSamplers[32];
}
@end

@implementation MetalBindingRecordingEncoder

- (void)setVertexBuffer:(id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index {
  if (index < 31) {
    vertexBuffers[index] = buffer;
    vertexOffsets[index] = offset;
  }
  vertexBufferBindCount++;
}

- (void)setVertexBufferOffset:(NSUInteger)offset atIndex:(NSUInteger)index {
  if (index < 31) {
    vertexOffsets[index] = offset;
  }
  vertexBufferOffsetCount++;
}

- (void)setFragmentBuffer:(id<MTLBuffer>)buffer
                   offset:(NSUInteger)offset
                  atIndex:(NSUInteger)index {
  if (index < 31) {
    fragmentBuffers[index] = buffer;
    fragmentOffsets[index] = offset;
  }
  fragmentBufferBindCount++;
}

- (void)setFragmentBufferOffset:(NSUInteger)offset atIndex:(NSUInteger)index {
  if (index < 31) {
    fragmentOffsets[index] = offset;
  }
  fragmentBufferOffsetCount++;
}

- (void)setVertexTexture:(id<MTLTexture>)texture atIndex:(NSUInteger)index {
  (void)texture;
  (void)index;
  vertexTextureBindCount++;
}

- (void)setVertexSamplerState:(id<MTLSamplerState>)sampler atIndex:(NSUInteger)index {
  (void)sampler;
  (void)index;
  vertexSamplerBindCount++;
}

- (void)setFragmentTexture:(id<MTLTexture>)texture atIndex:(NSUInteger)index {
  if (index < 32) {
    fragmentTextures[index] = texture;
  }
  fragmentTextureBindCount++;
}

- (void)setFragmentSamplerState:(id<MTLSamplerState>)sampler atIndex:(NSUInteger)index {
  if (index < 32) {
    fragmentSamplers[index] = sampler;
  }
  fragmentSamplerBindCount++;
}

- (void)drawPrimitives:(MTLPrimitiveType)primitiveType
           vertexStart:(NSUInteger)vertexStart
           vertexCount:(NSUInteger)vertexCount
         instanceCount:(NSUInteger)instanceCount
          baseInstance:(NSUInteger)baseInstance {
  (void)primitiveType;
  (void)vertexStart;
  (void)vertexCount;
  (void)instanceCount;
  (void)baseInstance;
  drawCount++;
}

- (void)drawIndexedPrimitives:(MTLPrimitiveType)primitiveType
                   indexCount:(NSUInteger)indexCount
                    indexType:(MTLIndexType)indexType
                  indexBuffer:(id<MTLBuffer>)indexBuffer
            indexBufferOffset:(NSUInteger)indexBufferOffset
                instanceCount:(NSUInteger)instanceCount
                   baseVertex:(NSInteger)baseVertex
                 baseInstance:(NSUInteger)baseInstance {
  (void)primitiveType;
  (void)indexCount;
  (void)indexType;
  (void)indexBuffer;
  (void)indexBufferOffset;
  (void)instanceCount;
  (void)baseVertex;
  (void)baseInstance;
  drawIndexedCount++;
}

- (void)endEncoding {
}

@end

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
                                                    const std::string& source) {
  ShaderModuleDescriptor desc = {};
  desc.stage = stage;
  desc.format = ShaderCodeFormat::MSL;
  desc.code = source;
  return gpu->createShaderModule(desc);
}

TGFX_TEST(MetalRenderPassTest, RejectsInvalidMSLSourceEncoding) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  const std::string source = R"(
#include <metal_stdlib>
using namespace metal;
fragment float4 main0() { return float4(1.0f); }
)";
  EXPECT_NE(MakeTestModule(gpu, ShaderStage::Fragment, source), nullptr);
  EXPECT_EQ(MakeTestModule(gpu, ShaderStage::Fragment, "\xff"), nullptr);
  // Validate all bytes, including those after an embedded null.
  EXPECT_EQ(MakeTestModule(gpu, ShaderStage::Fragment, source + '\0' + '\xff'), nullptr);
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

TGFX_TEST(MetalRenderPassTest, HardcodedTextureArraysSurvivePipelineChanges) {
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
fragment float4 main0(texture2d<float> a [[texture(2)]], sampler sa [[sampler(2)]],
                      texture2d<float> b [[texture(3)]], sampler sb [[sampler(3)]]) {
    return a.sample(sa, float2(0.5f)) + b.sample(sb, float2(0.5f));
}
)");
  desc.fragment.colorAttachments.emplace_back();
  auto separate = gpu->createRenderPipeline(desc);
  ASSERT_NE(separate, nullptr);
  desc.fragment.module = MakeTestModule(gpu, ShaderStage::Fragment, R"(
#include <metal_stdlib>
using namespace metal;
fragment float4 main0(array<texture2d<float>, 2> tex [[texture(2)]],
                      array<sampler, 2> sam [[sampler(2)]]) {
    return tex[0].sample(sam[0], float2(0.5f)) + tex[1].sample(sam[1], float2(0.5f));
}
)");
  auto arrayPipeline = gpu->createRenderPipeline(desc);
  ASSERT_NE(arrayPipeline, nullptr);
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
  for (int column = 0; column < 4; ++column) {
    pass->setPipeline(column % 2 == 0 ? separate : arrayPipeline);
    pass->setScissorRect(column, 0, 1, 1);
    pass->setTexture(2, texture, sampler);
    pass->setTexture(3, column == 1 || column == 2 ? blue : texture, sampler);
    pass->draw(PrimitiveType::Triangles, 3);
  }
  pass->end();
  encoder->copyTextureToBuffer(output, Rect::MakeWH(4, 1), readback, 0, 256);
  ASSERT_EQ(gpu->queue()->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
  gpu->queue()->waitUntilCompleted();
  auto pixels = readback->map(0, 16);
  ASSERT_NE(pixels, nullptr);
  const uint8_t expected[] = {255, 0, 0, 255, 255, 0, 255, 255, 255, 0, 255, 255, 255, 0, 0, 255};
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

namespace {

struct MetalStageSource {
  const char* code;
  std::map<std::string, unsigned> uniformSlots = {};
};

static const MetalStageSource kQuadVertexShader = {R"(
vertex float4 main0(Input in [[stage_in]]) {
    return float4(in.position, 0, 1);
}
)"};

static const MetalStageSource kOffsetFragmentShader = {R"(
fragment float4 main0(constant float4& color [[buffer(0)]]) {
    return color;
}
)",
                                                       {{"ColorBlock", 0}}};

static const MetalStageSource kSharedBindingVertexShader = {R"(
vertex float4 main0(Input in [[stage_in]], constant SharedBlock& block [[buffer(0)]]) {
    return float4(in.position * block.scale.xy, 0, 1);
}
)",
                                                            {{"SharedBlock", 0}}};

static const MetalStageSource kSharedBindingFragmentShader = {R"(
fragment float4 main0(constant SharedBlock& block [[buffer(0)]]) {
    return block.color;
}
)",
                                                              {{"SharedBlock", 0}}};

static const MetalStageSource kCountVertexShader = {R"(
vertex UVOutput main0(Input in [[stage_in]], constant float4& transform [[buffer(0)]],
                      texture2d<float> tex [[texture(0)]], sampler s [[sampler(0)]]) {
    float2 uv = in.position * 0.5f + 0.5f;
    return {float4(in.position * transform.xy, 0, 1), uv * tex.sample(s, uv, level(0)).a};
}
)",
                                                    {{"VertexBlock", 0}}};

static const MetalStageSource kCountFragmentShader = {R"(
fragment float4 main0(UVOutput in [[stage_in]], constant float4& color [[buffer(0)]],
                      texture2d<float> tex [[texture(0)]], sampler s [[sampler(0)]]) {
    return color * tex.sample(s, in.uv);
}
)",
                                                      {{"FragmentBlock", 0}}};

static const MetalStageSource kFixedUVVertexShader = {R"(
vertex UVOutput main0(Input in [[stage_in]]) {
    return {float4(in.position, 0, 1), float2(1.25f, 0.5f)};
}
)"};

static const MetalStageSource kFixedUVFragmentShader = {R"(
fragment float4 main0(UVOutput in [[stage_in]], texture2d<float> tex [[texture(0)]],
                      sampler s [[sampler(0)]]) {
    return tex.sample(s, in.uv);
}
)"};

static const MetalStageSource kRemapVertexShader = {R"(
vertex UVOutput main0(Input in [[stage_in]]) {
    return {float4(in.position, 0, 1), in.position * 0.5f + 0.5f};
}
)"};

static const MetalStageSource kRemapFragmentShaderA = {R"(
fragment float4 main0(UVOutput in [[stage_in]], texture2d<float> a [[texture(0)]],
                      sampler sa [[sampler(0)]], texture2d<float> b [[texture(1)]],
                      sampler sb [[sampler(1)]]) {
    return float4(a.sample(sa, in.uv).r, b.sample(sb, in.uv).g, 0, 1);
}
)"};

static const MetalStageSource kRemapFragmentShaderB = {R"(
fragment float4 main0(UVOutput in [[stage_in]], texture2d<float> b [[texture(0)]],
                      sampler sb [[sampler(0)]], texture2d<float> a [[texture(1)]],
                      sampler sa [[sampler(1)]]) {
    return float4(a.sample(sa, in.uv).r, b.sample(sb, in.uv).g, 0, 1);
}
)"};

static const MetalStageSource kVertexUniformShader = {R"(
vertex ColorOutput main0(Input in [[stage_in]], constant float4& pad [[buffer(0)]],
                         constant float4& color [[buffer(1)]]) {
    return {float4(in.position + pad.xy, 0, 1), color.rgb};
}
)",
                                                      {{"VertexPad", 0}, {"VertexColor", 1}}};

static const MetalStageSource kVertexColorFragmentShader = {R"(
fragment float4 main0(ColorOutput in [[stage_in]]) {
    return float4(in.color, 1);
}
)"};

static const MetalStageSource kVertex29Shader = {R"(
vertex ColorOutput main0(Input in [[stage_in]]) {
    return {float4(in.position, 0, 1), float3(0, 0, 1)};
}
)"};

static const MetalStageSource kVertexColor27Shader = {R"(
vertex ColorOutput main0(Input in [[stage_in]], constant float4& color [[buffer(27)]]) {
    return {float4(in.position, 0, 1), color.rgb};
}
)",
                                                      {{"VertexColor27", 27}}};

static std::shared_ptr<ShaderModule> CreateMetalStage(GPU* gpu, ShaderStage stage,
                                                      const MetalStageSource& source) {
  ShaderModuleDescriptor module = {};
  module.format = ShaderCodeFormat::MSL;
  module.stage = stage;
  module.uniformSlots = source.uniformSlots;
  module.code = R"(
#include <metal_stdlib>
using namespace metal;
struct Input { float2 position [[attribute(0)]]; };
struct UVOutput { float4 position [[position]]; float2 uv; };
struct ColorOutput { float4 position [[position]]; float3 color; };
struct SharedBlock { float4 scale; float4 color; };
)";
  module.code += source.code;
  return gpu->createShaderModule(module);
}

static std::shared_ptr<RenderPipeline> CreateMSLPipelineWithVertexLayouts(
    GPU* gpu, const MetalStageSource& vertexCode, const MetalStageSource& fragmentCode,
    BindingLayout layout, std::vector<VertexBufferLayout> vertexLayouts) {
  auto vertexShader = CreateMetalStage(gpu, ShaderStage::Vertex, vertexCode);
  auto fragmentShader = CreateMetalStage(gpu, ShaderStage::Fragment, fragmentCode);
  if (!vertexShader || !fragmentShader) return nullptr;
  RenderPipelineDescriptor descriptor = {};
  descriptor.vertex.bufferLayouts = std::move(vertexLayouts);
  descriptor.vertex.module = vertexShader;
  descriptor.fragment.module = fragmentShader;
  descriptor.fragment.colorAttachments.push_back({});
  descriptor.layout = std::move(layout);
  return gpu->createRenderPipeline(descriptor);
}

static std::shared_ptr<RenderPipeline> CreateMSLPipeline(GPU* gpu,
                                                         const MetalStageSource& vertexCode,
                                                         const MetalStageSource& fragmentCode,
                                                         BindingLayout layout) {
  Attribute position = {"inPosition", VertexFormat::Float2};
  VertexBufferLayout vertexLayout({position}, VertexStepMode::Vertex);
  return CreateMSLPipelineWithVertexLayouts(gpu, vertexCode, fragmentCode, std::move(layout),
                                            {vertexLayout});
}

static std::vector<VertexBufferLayout> CreateVertexLayoutsAtSlot(unsigned slot) {
  std::vector<VertexBufferLayout> layouts(slot + 1);
  Attribute position = {"inPosition", VertexFormat::Float2};
  layouts[slot] = VertexBufferLayout({position}, VertexStepMode::Vertex);
  return layouts;
}

static std::shared_ptr<GPUBuffer> CreateFilledBuffer(GPU* gpu, uint32_t usage, const void* data,
                                                     size_t size) {
  auto buffer = gpu->createBuffer(size, usage);
  if (buffer == nullptr) {
    return nullptr;
  }
  void* destination = buffer->map();
  if (destination == nullptr) {
    return nullptr;
  }
  memcpy(destination, data, size);
  buffer->unmap();
  return buffer;
}

static std::shared_ptr<GPUBuffer> CreateQuadVertexBuffer(GPU* gpu) {
  const float vertices[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
  return CreateFilledBuffer(gpu, GPUBufferUsage::VERTEX, vertices, sizeof(vertices));
}

static std::shared_ptr<GPUBuffer> CreateQuadIndexBuffer(GPU* gpu) {
  const uint16_t indices[] = {0, 1, 2, 2, 1, 3};
  return CreateFilledBuffer(gpu, GPUBufferUsage::INDEX, indices, sizeof(indices));
}

static std::shared_ptr<Texture> CreateRenderTarget(GPU* gpu, int width, int height) {
  TextureDescriptor descriptor(width, height, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  return gpu->createTexture(descriptor);
}

static std::shared_ptr<Texture> CreateSampledTexture(GPU* gpu, int width, int height,
                                                     const uint8_t* pixels, size_t rowBytes) {
  TextureDescriptor descriptor(width, height, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::TEXTURE_BINDING);
  auto texture = gpu->createTexture(descriptor);
  if (texture == nullptr) {
    return nullptr;
  }
  gpu->queue()->writeTexture(texture, Rect::MakeWH(width, height), pixels, rowBytes);
  return texture;
}

static std::shared_ptr<Texture> CreateSolidTexture(GPU* gpu, uint8_t red, uint8_t green,
                                                   uint8_t blue) {
  const uint8_t pixels[] = {red, green, blue, 255};
  return CreateSampledTexture(gpu, 1, 1, pixels, 4);
}

static bool ReadTargetPixel(MetalGPU* gpu, const std::shared_ptr<Texture>& texture, int x, int y,
                            std::array<uint8_t, 4>& pixel) {
  auto buffer = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  auto encoder = gpu->createCommandEncoder();
  if (buffer == nullptr || encoder == nullptr) {
    return false;
  }
  if (!encoder->copyTextureToBuffer(texture, Rect::MakeXYWH(x, y, 1, 1), buffer, 0, 256)) {
    return false;
  }
  auto commandBuffer = encoder->finish();
  if (commandBuffer == nullptr) {
    return false;
  }
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();
  auto pixels = static_cast<const uint8_t*>(buffer->map(0, 4));
  if (pixels == nullptr) {
    return false;
  }
  memcpy(pixel.data(), pixels, pixel.size());
  buffer->unmap();
  return true;
}

static void ExpectTargetRGB(MetalGPU* gpu, const std::shared_ptr<Texture>& target, int x, int y,
                            uint8_t red, uint8_t green, uint8_t blue) {
  std::array<uint8_t, 4> pixel = {};
  ASSERT_TRUE(ReadTargetPixel(gpu, target, x, y, pixel));
  EXPECT_NEAR(pixel[0], red, 1);
  EXPECT_NEAR(pixel[1], green, 1);
  EXPECT_NEAR(pixel[2], blue, 1);
}

static void SubmitPass(MetalGPU* gpu, const std::shared_ptr<RenderPass>& renderPass,
                       const std::shared_ptr<CommandEncoder>& commandEncoder) {
  renderPass->end();
  auto commandBuffer = commandEncoder->finish();
  ASSERT_TRUE(commandBuffer != nullptr);
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();
}

static MetalBindingRecordingEncoder* InstallBindingRecorder(MetalRenderPass* renderPass) {
  auto encoder = renderPass->renderEncoder;
  [encoder endEncoding];
  [encoder release];
  renderPass->renderEncoder = nil;
  auto recorder = [[MetalBindingRecordingEncoder alloc] init];
  renderPass->renderEncoder = (id<MTLRenderCommandEncoder>)recorder;
  return recorder;
}

}  // namespace

TGFX_TEST(MetalRenderPassTest, UniformOffsetAndBufferUpdates) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<MetalGPU*>(context->gpu());

  BindingLayout layout = {};
  layout.uniformBlocks = {{"ColorBlock", 5, ShaderVisibility::Fragment}};
  auto pipeline = CreateMSLPipeline(gpu, kQuadVertexShader, kOffsetFragmentShader, layout);
  ASSERT_TRUE(pipeline != nullptr);
  auto vertexBuffer = CreateQuadVertexBuffer(gpu);
  ASSERT_TRUE(vertexBuffer != nullptr);

  const float colors[] = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f};
  auto uniformBuffer = gpu->createBuffer(768, GPUBufferUsage::UNIFORM);
  ASSERT_TRUE(uniformBuffer != nullptr);
  for (size_t index = 0; index < 3; ++index) {
    auto destination = static_cast<float*>(uniformBuffer->map(index * 256, 16));
    ASSERT_TRUE(destination != nullptr);
    memcpy(destination, &colors[index * 4], 16);
    uniformBuffer->unmap();
  }
  auto secondUniformBuffer = gpu->createBuffer(256, GPUBufferUsage::UNIFORM);
  ASSERT_TRUE(secondUniformBuffer != nullptr);
  auto secondData = static_cast<float*>(secondUniformBuffer->map());
  ASSERT_TRUE(secondData != nullptr);
  secondData[0] = 1.0f;
  secondData[1] = 1.0f;
  secondData[2] = 0.0f;
  secondData[3] = 1.0f;
  secondUniformBuffer->unmap();

  auto target = CreateRenderTarget(gpu, 4, 4);
  ASSERT_TRUE(target != nullptr);
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);
  RenderPassDescriptor descriptor(target, LoadAction::Clear, StoreAction::Store,
                                  Color::Transparent().premultiply());
  auto renderPass = commandEncoder->beginRenderPass(descriptor);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setPipeline(pipeline);
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->setUniformBuffer(5, uniformBuffer, 0, 16);
  renderPass->setScissorRect(0, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setUniformBuffer(5, uniformBuffer, 256, 16);
  renderPass->setScissorRect(1, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setUniformBuffer(5, uniformBuffer, 512, 16);
  renderPass->setScissorRect(2, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setUniformBuffer(5, secondUniformBuffer, 0, 16);
  renderPass->setScissorRect(3, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  SubmitPass(gpu, renderPass, commandEncoder);
  ExpectTargetRGB(gpu, target, 0, 1, 255, 0, 0);
  ExpectTargetRGB(gpu, target, 1, 1, 0, 255, 0);
  ExpectTargetRGB(gpu, target, 2, 1, 0, 0, 255);
  ExpectTargetRGB(gpu, target, 3, 1, 255, 255, 0);
}

TGFX_TEST(MetalRenderPassTest, SharedUniformBindingRendersCorrectly) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<MetalGPU*>(context->gpu());

  BindingLayout layout = {};
  layout.uniformBlocks = {{"SharedBlock", 12, ShaderVisibility::VertexFragment}};
  auto pipeline =
      CreateMSLPipeline(gpu, kSharedBindingVertexShader, kSharedBindingFragmentShader, layout);
  ASSERT_TRUE(pipeline != nullptr);
  auto vertexBuffer = CreateQuadVertexBuffer(gpu);
  ASSERT_TRUE(vertexBuffer != nullptr);
  const float values[] = {0.5f, 0.5f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f};
  auto uniformBuffer = CreateFilledBuffer(gpu, GPUBufferUsage::UNIFORM, values, sizeof(values));
  ASSERT_TRUE(uniformBuffer != nullptr);

  auto target = CreateRenderTarget(gpu, 4, 4);
  ASSERT_TRUE(target != nullptr);
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);
  RenderPassDescriptor descriptor(target, LoadAction::Clear, StoreAction::Store,
                                  Color::Transparent().premultiply());
  auto renderPass = commandEncoder->beginRenderPass(descriptor);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->setUniformBuffer(12, uniformBuffer, 0, 32);
  renderPass->setPipeline(pipeline);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  SubmitPass(gpu, renderPass, commandEncoder);
  ExpectTargetRGB(gpu, target, 2, 2, 0, 255, 0);
  ExpectTargetRGB(gpu, target, 0, 0, 0, 0, 0);
}

TGFX_TEST(MetalRenderPassTest, TextureAndSamplerUpdates) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<MetalGPU*>(context->gpu());

  BindingLayout layout = {};
  layout.textureSamplers = {{"tex", 7, ShaderVisibility::Fragment}};
  auto pipeline = CreateMSLPipeline(gpu, kFixedUVVertexShader, kFixedUVFragmentShader, layout);
  ASSERT_TRUE(pipeline != nullptr);
  auto vertexBuffer = CreateQuadVertexBuffer(gpu);
  ASSERT_TRUE(vertexBuffer != nullptr);
  const uint8_t pixelsA[] = {255, 0, 0, 255, 0, 255, 0, 255};
  const uint8_t pixelsB[] = {0, 0, 255, 255, 255, 255, 0, 255};
  auto textureA = CreateSampledTexture(gpu, 2, 1, pixelsA, 8);
  auto textureB = CreateSampledTexture(gpu, 2, 1, pixelsB, 8);
  ASSERT_TRUE(textureA != nullptr);
  ASSERT_TRUE(textureB != nullptr);
  SamplerDescriptor clampDescriptor = {};
  auto clampSampler = gpu->createSampler(clampDescriptor);
  SamplerDescriptor repeatDescriptor = {};
  repeatDescriptor.addressModeX = AddressMode::Repeat;
  auto repeatSampler = gpu->createSampler(repeatDescriptor);
  ASSERT_TRUE(clampSampler != nullptr);
  ASSERT_TRUE(repeatSampler != nullptr);

  auto target = CreateRenderTarget(gpu, 4, 4);
  ASSERT_TRUE(target != nullptr);
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);
  RenderPassDescriptor descriptor(target, LoadAction::Clear, StoreAction::Store,
                                  Color::Transparent().premultiply());
  auto renderPass = commandEncoder->beginRenderPass(descriptor);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->setPipeline(pipeline);
  renderPass->setTexture(7, textureA, clampSampler);
  renderPass->setScissorRect(0, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setTexture(7, textureA, repeatSampler);
  renderPass->setScissorRect(1, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setTexture(7, textureB, repeatSampler);
  textureA.reset();
  renderPass->setScissorRect(2, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  SubmitPass(gpu, renderPass, commandEncoder);
  ExpectTargetRGB(gpu, target, 0, 1, 0, 255, 0);
  ExpectTargetRGB(gpu, target, 1, 1, 255, 0, 0);
  ExpectTargetRGB(gpu, target, 2, 1, 0, 0, 255);
}

TGFX_TEST(MetalRenderPassTest, PipelineRemapsTextureBindings) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<MetalGPU*>(context->gpu());

  BindingLayout layoutA = {};
  layoutA.textureSamplers = {{"texA", 7, ShaderVisibility::Fragment},
                             {"texB", 9, ShaderVisibility::Fragment}};
  BindingLayout layoutB = {};
  layoutB.textureSamplers = {{"texB", 9, ShaderVisibility::Fragment},
                             {"texA", 7, ShaderVisibility::Fragment}};
  auto pipelineA = CreateMSLPipeline(gpu, kRemapVertexShader, kRemapFragmentShaderA, layoutA);
  auto pipelineB = CreateMSLPipeline(gpu, kRemapVertexShader, kRemapFragmentShaderB, layoutB);
  ASSERT_TRUE(pipelineA != nullptr);
  ASSERT_TRUE(pipelineB != nullptr);
  auto vertexBuffer = CreateQuadVertexBuffer(gpu);
  ASSERT_TRUE(vertexBuffer != nullptr);
  auto redTexture = CreateSolidTexture(gpu, 255, 0, 0);
  auto greenTexture = CreateSolidTexture(gpu, 0, 255, 0);
  ASSERT_TRUE(redTexture != nullptr);
  ASSERT_TRUE(greenTexture != nullptr);
  auto sampler = gpu->createSampler(SamplerDescriptor());
  ASSERT_TRUE(sampler != nullptr);

  auto target = CreateRenderTarget(gpu, 6, 4);
  ASSERT_TRUE(target != nullptr);
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);
  RenderPassDescriptor descriptor(target, LoadAction::Clear, StoreAction::Store,
                                  Color::Transparent().premultiply());
  auto renderPass = commandEncoder->beginRenderPass(descriptor);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->setTexture(7, redTexture, sampler);
  renderPass->setTexture(9, greenTexture, sampler);
  renderPass->setPipeline(pipelineA);
  renderPass->setScissorRect(0, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setPipeline(pipelineB);
  renderPass->setScissorRect(1, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setPipeline(pipelineA);
  renderPass->setScissorRect(2, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  SubmitPass(gpu, renderPass, commandEncoder);
  ExpectTargetRGB(gpu, target, 0, 1, 255, 255, 0);
  ExpectTargetRGB(gpu, target, 1, 1, 255, 255, 0);
  ExpectTargetRGB(gpu, target, 2, 1, 255, 255, 0);
}

TGFX_TEST(MetalRenderPassTest, VertexBufferAndUniformSharePhysicalSlot) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<MetalGPU*>(context->gpu());

  BindingLayout layoutA = {};
  layoutA.uniformBlocks = {{"VertexPad", 5, ShaderVisibility::Vertex},
                           {"VertexColor", 6, ShaderVisibility::Vertex}};
  auto pipelineA =
      CreateMSLPipeline(gpu, kVertexUniformShader, kVertexColorFragmentShader, layoutA);
  BindingLayout layoutB = {};
  auto pipelineB = CreateMSLPipelineWithVertexLayouts(
      gpu, kVertex29Shader, kVertexColorFragmentShader, layoutB, CreateVertexLayoutsAtSlot(29));
  ASSERT_TRUE(pipelineA != nullptr);
  ASSERT_TRUE(pipelineB != nullptr);
  auto vertexBuffer = CreateQuadVertexBuffer(gpu);
  ASSERT_TRUE(vertexBuffer != nullptr);
  const float padData[] = {0.0f, 0.0f, 0.0f, 0.0f};
  const float greenData[] = {0.0f, 1.0f, 0.0f, 1.0f};
  auto padBuffer = CreateFilledBuffer(gpu, GPUBufferUsage::UNIFORM, padData, sizeof(padData));
  auto colorBuffer = CreateFilledBuffer(gpu, GPUBufferUsage::UNIFORM, greenData, sizeof(greenData));
  ASSERT_TRUE(padBuffer != nullptr);
  ASSERT_TRUE(colorBuffer != nullptr);

  auto target = CreateRenderTarget(gpu, 5, 4);
  ASSERT_TRUE(target != nullptr);
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);
  RenderPassDescriptor descriptor(target, LoadAction::Clear, StoreAction::Store,
                                  Color::Transparent().premultiply());
  auto renderPass = commandEncoder->beginRenderPass(descriptor);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->setUniformBuffer(5, padBuffer, 0, 16);
  renderPass->setUniformBuffer(6, colorBuffer, 0, 16);
  renderPass->setPipeline(pipelineA);
  renderPass->setScissorRect(0, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setPipeline(pipelineB);
  renderPass->setVertexBuffer(29, vertexBuffer);
  renderPass->setScissorRect(1, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setPipeline(pipelineA);
  renderPass->setScissorRect(2, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setPipeline(pipelineB);
  renderPass->setVertexBuffer(29, vertexBuffer);
  renderPass->setScissorRect(3, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setPipeline(pipelineA);
  renderPass->setScissorRect(4, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  SubmitPass(gpu, renderPass, commandEncoder);
  ExpectTargetRGB(gpu, target, 0, 1, 0, 255, 0);
  ExpectTargetRGB(gpu, target, 1, 1, 0, 0, 255);
  ExpectTargetRGB(gpu, target, 2, 1, 0, 255, 0);
  ExpectTargetRGB(gpu, target, 3, 1, 0, 0, 255);
  ExpectTargetRGB(gpu, target, 4, 1, 0, 255, 0);
}

TGFX_TEST(MetalRenderPassTest, VertexBufferRestoredAfterUniformOverwrite) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<MetalGPU*>(context->gpu());

  BindingLayout layoutColor = {};
  layoutColor.uniformBlocks = {{"VertexColor27", 6, ShaderVisibility::Vertex}};
  auto colorPipeline =
      CreateMSLPipeline(gpu, kVertexColor27Shader, kVertexColorFragmentShader, layoutColor);
  BindingLayout layoutVertex = {};
  auto vertexPipeline = CreateMSLPipelineWithVertexLayouts(
      gpu, kVertex29Shader, kVertexColorFragmentShader, layoutVertex, CreateVertexLayoutsAtSlot(3));
  ASSERT_TRUE(colorPipeline != nullptr);
  ASSERT_TRUE(vertexPipeline != nullptr);
  auto vertexBuffer = CreateQuadVertexBuffer(gpu);
  ASSERT_TRUE(vertexBuffer != nullptr);
  const float greenData[] = {0.0f, 1.0f, 0.0f, 1.0f};
  auto colorBuffer = CreateFilledBuffer(gpu, GPUBufferUsage::UNIFORM, greenData, sizeof(greenData));
  ASSERT_TRUE(colorBuffer != nullptr);

  auto target = CreateRenderTarget(gpu, 3, 4);
  ASSERT_TRUE(target != nullptr);
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);
  RenderPassDescriptor descriptor(target, LoadAction::Clear, StoreAction::Store,
                                  Color::Transparent().premultiply());
  auto renderPass = commandEncoder->beginRenderPass(descriptor);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->setUniformBuffer(6, colorBuffer, 0, 16);
  renderPass->setPipeline(vertexPipeline);
  renderPass->setVertexBuffer(3, vertexBuffer);
  renderPass->setScissorRect(0, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setPipeline(colorPipeline);
  renderPass->setScissorRect(1, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->setPipeline(vertexPipeline);
  renderPass->setVertexBuffer(3, vertexBuffer);
  renderPass->setScissorRect(2, 0, 1, 4);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  SubmitPass(gpu, renderPass, commandEncoder);
  ExpectTargetRGB(gpu, target, 0, 1, 0, 0, 255);
  ExpectTargetRGB(gpu, target, 1, 1, 0, 255, 0);
  ExpectTargetRGB(gpu, target, 2, 1, 0, 0, 255);
}

TGFX_TEST(MetalRenderPassTest, NativeBindingsAreDeduplicated) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<MetalGPU*>(context->gpu());

  BindingLayout layout = {};
  layout.uniformBlocks = {{"VertexBlock", 5, ShaderVisibility::Vertex},
                          {"FragmentBlock", 9, ShaderVisibility::Fragment}};
  layout.textureSamplers = {{"tex", 7, ShaderVisibility::VertexFragment}};
  auto pipeline = CreateMSLPipeline(gpu, kCountVertexShader, kCountFragmentShader, layout);
  ASSERT_TRUE(pipeline != nullptr);
  auto vertexBuffer = CreateQuadVertexBuffer(gpu);
  auto indexBuffer = CreateQuadIndexBuffer(gpu);
  auto uniformBuffer = gpu->createBuffer(1024, GPUBufferUsage::UNIFORM);
  auto secondUniformBuffer = gpu->createBuffer(1024, GPUBufferUsage::UNIFORM);
  auto texture = CreateSolidTexture(gpu, 255, 0, 0);
  auto secondTexture = CreateSolidTexture(gpu, 0, 255, 0);
  auto sampler = gpu->createSampler(SamplerDescriptor());
  SamplerDescriptor linearDescriptor = {};
  linearDescriptor.minFilter = FilterMode::Linear;
  linearDescriptor.magFilter = FilterMode::Linear;
  auto secondSampler = gpu->createSampler(linearDescriptor);
  ASSERT_TRUE(vertexBuffer != nullptr);
  ASSERT_TRUE(indexBuffer != nullptr);
  ASSERT_TRUE(uniformBuffer != nullptr);
  ASSERT_TRUE(secondUniformBuffer != nullptr);
  ASSERT_TRUE(texture != nullptr);
  ASSERT_TRUE(secondTexture != nullptr);
  ASSERT_TRUE(sampler != nullptr);
  ASSERT_TRUE(secondSampler != nullptr);

  auto target = CreateRenderTarget(gpu, 4, 4);
  ASSERT_TRUE(target != nullptr);
  auto commandEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(commandEncoder != nullptr);
  RenderPassDescriptor descriptor(target, LoadAction::Clear, StoreAction::Store,
                                  Color::Transparent().premultiply());
  auto renderPass = commandEncoder->beginRenderPass(descriptor);
  ASSERT_TRUE(renderPass != nullptr);
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->setIndexBuffer(indexBuffer);
  renderPass->setUniformBuffer(5, uniformBuffer, 0, 16);
  renderPass->setUniformBuffer(9, uniformBuffer, 0, 16);
  renderPass->setTexture(7, texture, sampler);
  renderPass->setPipeline(pipeline);
  auto metalPass = std::static_pointer_cast<MetalRenderPass>(renderPass);
  auto recorder = InstallBindingRecorder(metalPass.get());
  auto uniformNative = static_cast<MetalBuffer*>(uniformBuffer.get())->metalBuffer();
  auto secondNative = static_cast<MetalBuffer*>(secondUniformBuffer.get())->metalBuffer();

  renderPass->drawIndexed(PrimitiveType::Triangles, 6);
  EXPECT_EQ(recorder->vertexBufferBindCount, 1u);
  EXPECT_EQ(recorder->fragmentBufferBindCount, 1u);
  EXPECT_EQ(recorder->vertexTextureBindCount, 1u);
  EXPECT_EQ(recorder->fragmentTextureBindCount, 1u);
  EXPECT_EQ(recorder->vertexSamplerBindCount, 1u);
  EXPECT_EQ(recorder->fragmentSamplerBindCount, 1u);
  EXPECT_EQ(recorder->drawIndexedCount, 1u);
  EXPECT_EQ(recorder->vertexBuffers[0], uniformNative);
  EXPECT_EQ(recorder->vertexOffsets[0], 0u);
  EXPECT_EQ(recorder->fragmentBuffers[0], uniformNative);
  EXPECT_EQ(recorder->fragmentOffsets[0], 0u);
  renderPass->draw(PrimitiveType::Triangles, 3);
  EXPECT_EQ(recorder->vertexBufferBindCount, 1u);
  EXPECT_EQ(recorder->vertexBufferOffsetCount, 0u);
  EXPECT_EQ(recorder->fragmentBufferBindCount, 1u);
  EXPECT_EQ(recorder->fragmentBufferOffsetCount, 0u);
  EXPECT_EQ(recorder->vertexTextureBindCount, 1u);
  EXPECT_EQ(recorder->fragmentTextureBindCount, 1u);
  EXPECT_EQ(recorder->vertexSamplerBindCount, 1u);
  EXPECT_EQ(recorder->fragmentSamplerBindCount, 1u);
  EXPECT_EQ(recorder->drawCount, 1u);

  renderPass->setUniformBuffer(5, uniformBuffer, 256, 16);
  renderPass->draw(PrimitiveType::Triangles, 3);
  EXPECT_EQ(recorder->vertexBufferBindCount, 1u);
  EXPECT_EQ(recorder->vertexBufferOffsetCount, 1u);
  EXPECT_EQ(recorder->fragmentBufferBindCount, 1u);
  EXPECT_EQ(recorder->vertexBuffers[0], uniformNative);
  EXPECT_EQ(recorder->vertexOffsets[0], 256u);
  renderPass->setUniformBuffer(5, uniformBuffer, 256, 16);
  renderPass->draw(PrimitiveType::Triangles, 3);
  EXPECT_EQ(recorder->vertexBufferOffsetCount, 1u);

  renderPass->setUniformBuffer(5, secondUniformBuffer, 0, 16);
  renderPass->draw(PrimitiveType::Triangles, 3);
  EXPECT_EQ(recorder->vertexBufferBindCount, 2u);
  EXPECT_EQ(recorder->vertexBufferOffsetCount, 1u);
  EXPECT_EQ(recorder->vertexBuffers[0], secondNative);
  EXPECT_EQ(recorder->vertexOffsets[0], 0u);

  renderPass->setUniformBuffer(9, uniformBuffer, 256, 16);
  renderPass->draw(PrimitiveType::Triangles, 3);
  EXPECT_EQ(recorder->fragmentBufferBindCount, 1u);
  EXPECT_EQ(recorder->fragmentBufferOffsetCount, 1u);
  EXPECT_EQ(recorder->fragmentBuffers[0], uniformNative);
  EXPECT_EQ(recorder->fragmentOffsets[0], 256u);

  renderPass->setTexture(7, secondTexture, sampler);
  renderPass->draw(PrimitiveType::Triangles, 3);
  EXPECT_EQ(recorder->vertexTextureBindCount, 2u);
  EXPECT_EQ(recorder->fragmentTextureBindCount, 2u);
  EXPECT_EQ(recorder->vertexSamplerBindCount, 1u);
  EXPECT_EQ(recorder->fragmentSamplerBindCount, 1u);

  renderPass->setTexture(7, secondTexture, secondSampler);
  renderPass->draw(PrimitiveType::Triangles, 3);
  EXPECT_EQ(recorder->vertexTextureBindCount, 2u);
  EXPECT_EQ(recorder->fragmentTextureBindCount, 2u);
  EXPECT_EQ(recorder->vertexSamplerBindCount, 2u);
  EXPECT_EQ(recorder->fragmentSamplerBindCount, 2u);

  renderPass->setUniformBuffer(77, uniformBuffer, 0, 16);
  renderPass->draw(PrimitiveType::Triangles, 3);
  EXPECT_EQ(recorder->vertexBufferBindCount, 2u);
  EXPECT_EQ(recorder->fragmentBufferBindCount, 1u);
  SubmitPass(gpu, renderPass, commandEncoder);

  auto secondEncoder = gpu->createCommandEncoder();
  ASSERT_TRUE(secondEncoder != nullptr);
  auto secondPass = secondEncoder->beginRenderPass(descriptor);
  ASSERT_TRUE(secondPass != nullptr);
  secondPass->setVertexBuffer(0, vertexBuffer);
  secondPass->setUniformBuffer(5, secondUniformBuffer, 0, 16);
  secondPass->setUniformBuffer(9, uniformBuffer, 256, 16);
  secondPass->setTexture(7, secondTexture, secondSampler);
  secondPass->setPipeline(pipeline);
  auto metalSecondPass = std::static_pointer_cast<MetalRenderPass>(secondPass);
  auto secondRecorder = InstallBindingRecorder(metalSecondPass.get());
  secondPass->draw(PrimitiveType::Triangles, 3);
  EXPECT_EQ(secondRecorder->vertexBufferBindCount, 1u);
  EXPECT_EQ(secondRecorder->fragmentBufferBindCount, 1u);
  EXPECT_EQ(secondRecorder->vertexTextureBindCount, 1u);
  EXPECT_EQ(secondRecorder->fragmentTextureBindCount, 1u);
  EXPECT_EQ(secondRecorder->vertexSamplerBindCount, 1u);
  EXPECT_EQ(secondRecorder->fragmentSamplerBindCount, 1u);
  SubmitPass(gpu, secondPass, secondEncoder);
}

}  // namespace tgfx
