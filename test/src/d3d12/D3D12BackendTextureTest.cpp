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

#include <array>
#include <chrono>
#include <cstring>
#include <future>
#include <memory>
#include <thread>
#include <utility>
#include "gpu/d3d12/D3D12GPU.h"
#include "gpu/d3d12/D3D12Semaphore.h"
#include "gpu/d3d12/D3D12Texture.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Backend.h"
#include "tgfx/gpu/CommandBuffer.h"
#include "tgfx/gpu/GPUBuffer.h"
#include "tgfx/gpu/ShaderVisibility.h"
#include "tgfx/gpu/Texture.h"
#include "tgfx/gpu/d3d12/D3D12Device.h"
#include "tgfx/gpu/d3d12/D3D12Types.h"
#include "utils/TestUtils.h"

namespace tgfx {

TGFX_TEST(D3D12BackendTextureTest, LogicalSize) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  ASSERT_TRUE(gpu != nullptr);

  const int physicalSize = 200;
  const int logicalSize = 100;

  TextureDescriptor descriptor(physicalSize, physicalSize, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto texture = gpu->createTexture(descriptor);
  ASSERT_TRUE(texture != nullptr);

  {
    auto backendTexture = texture->getBackendTexture();
    D3D12TextureInfo info = {};
    ASSERT_TRUE(backendTexture.getD3D12TextureInfo(&info));
    BackendTexture logicalTexture(info, logicalSize, logicalSize);
    auto imported = gpu->importBackendTexture(
        logicalTexture, TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING, false);
    ASSERT_TRUE(imported != nullptr);
    EXPECT_EQ(imported->width(), logicalSize);
    EXPECT_EQ(imported->height(), logicalSize);
    auto roundTrip = imported->getBackendTexture();
    ASSERT_TRUE(roundTrip.isValid());
    EXPECT_EQ(roundTrip.width(), logicalSize);
    EXPECT_EQ(roundTrip.height(), logicalSize);
  }

  {
    auto backendRenderTarget = texture->getBackendRenderTarget();
    D3D12TextureInfo info = {};
    ASSERT_TRUE(backendRenderTarget.getD3D12TextureInfo(&info));
    BackendRenderTarget logicalRenderTarget(info, logicalSize, logicalSize);
    auto imported = gpu->importBackendRenderTarget(logicalRenderTarget);
    ASSERT_TRUE(imported != nullptr);
    EXPECT_EQ(imported->width(), logicalSize);
    EXPECT_EQ(imported->height(), logicalSize);
    auto roundTrip = imported->getBackendRenderTarget();
    ASSERT_TRUE(roundTrip.isValid());
    EXPECT_EQ(roundTrip.width(), logicalSize);
    EXPECT_EQ(roundTrip.height(), logicalSize);
  }
}

TGFX_TEST(D3D12BackendTextureTest, ReadbackWaitsForSubmittedCopy) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  TextureDescriptor descriptor(1, 1, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT);
  auto texture = gpu->createTexture(descriptor);
  auto buffer = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  ASSERT_TRUE(texture != nullptr);
  ASSERT_TRUE(buffer != nullptr);
  EXPECT_FALSE(buffer->isReady());

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);
  auto pass = encoder->beginRenderPass(RenderPassDescriptor(texture, LoadAction::Clear));
  ASSERT_TRUE(pass != nullptr);
  pass->end();
  ASSERT_TRUE(encoder->copyTextureToBuffer(texture, Rect::MakeWH(1, 1), buffer, 0, 256));
  auto commands = encoder->finish();
  ASSERT_TRUE(commands != nullptr);

  ComPtr<ID3D12Fence> fence;
  ASSERT_TRUE(
      SUCCEEDED(gpu->device()->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));
  auto dependency = D3D12Semaphore::MakeFrom(gpu, fence, 1);
  ASSERT_TRUE(dependency != nullptr);
  auto queue = gpu->queue();
  queue->waitSemaphore(std::move(dependency));
  auto result = queue->submit(std::move(commands));
  EXPECT_EQ(result, CommandQueue::SubmitResult::Submitted);
  EXPECT_FALSE(buffer->isReady());
  if (auto pixels = buffer->map()) {
    buffer->unmap();
    ADD_FAILURE() << "Readback was mapped before the GPU wrote it";
  }
  ASSERT_TRUE(SUCCEEDED(fence->Signal(1)));
  queue->waitUntilCompleted();
  EXPECT_TRUE(buffer->isReady());
  auto pixels = buffer->map();
  ASSERT_TRUE(pixels != nullptr);
  buffer->unmap();
}

TGFX_TEST(D3D12BackendTextureTest, MultiplePendingSignalsAreAllSubmitted) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  auto queue = gpu->queue();
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto commands = encoder->finish();
  ASSERT_NE(commands, nullptr);
  auto first = std::static_pointer_cast<D3D12Semaphore>(queue->insertSemaphore());
  auto second = std::static_pointer_cast<D3D12Semaphore>(queue->insertSemaphore());
  if (first == nullptr || second == nullptr) {
    queue->submit(nullptr);
    FAIL() << "Could not insert two D3D12 semaphores";
  }
  ASSERT_EQ(queue->submit(std::move(commands)), CommandQueue::SubmitResult::Submitted);
  queue->waitUntilCompleted();
  EXPECT_EQ(first->d3d12Fence()->GetCompletedValue(), 1u);
  EXPECT_EQ(second->d3d12Fence()->GetCompletedValue(), 1u);
  EXPECT_EQ(first->signalValue(), 1u);
  EXPECT_EQ(second->signalValue(), 1u);
}

#ifdef TGFX_D3D12_TEST_HOOKS
TGFX_TEST(D3D12BackendTextureTest, PartialSignalFailurePreservesTargetSignal) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->clear(Color::Green());
  auto recording = context->flush();
  ASSERT_NE(recording, nullptr);
  auto queue = gpu->queue();
  auto failed = std::static_pointer_cast<D3D12Semaphore>(queue->insertSemaphore());
  ASSERT_NE(failed, nullptr);

  gpu->failNextExternalSemaphoreSignalForTesting();
  BackendSemaphore targetSignal = {};
  auto submitted = context->submit(std::move(recording), false, &targetSignal);
  queue->waitUntilCompleted();
  EXPECT_TRUE(submitted);
  EXPECT_EQ(gpu->device()->GetDeviceRemovedReason(), S_OK);
  EXPECT_EQ(failed->signalValue(), 0u);
  EXPECT_EQ(failed->d3d12Fence()->GetCompletedValue(), 0u);
  D3D12SyncInfo info = {};
  ASSERT_TRUE(targetSignal.getD3D12Sync(&info));
  ComPtr<ID3D12Fence> targetFence;
  targetFence.Attach(const_cast<ID3D12Fence*>(static_cast<const ID3D12Fence*>(info.fence)));
  EXPECT_EQ(info.value, 1u);
  EXPECT_EQ(targetFence->GetCompletedValue(), 1u);
}

TGFX_TEST(D3D12BackendTextureTest, FailedTargetSignalIsNotExported) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->clear(Color::Green());
  auto recording = context->flush();
  ASSERT_NE(recording, nullptr);

  gpu->failNextExternalSemaphoreSignalForTesting();
  BackendSemaphore targetSignal = {};
  EXPECT_TRUE(context->submit(std::move(recording), true, &targetSignal));
  EXPECT_EQ(gpu->device()->GetDeviceRemovedReason(), S_OK);
  EXPECT_FALSE(targetSignal.isInitialized());
}
#endif

static void DestroyD3D12Device(std::shared_ptr<D3D12Device> device) {
  device.reset();
}

TGFX_TEST(D3D12BackendTextureTest, DeviceDestructionKeepsBlockedUploadAlive) {
  auto device = D3D12Device::MakeWarp();
  if (device == nullptr) {
    GTEST_SKIP() << "D3D12 WARP not available";
  }
  auto context = device->lockContext();
  ASSERT_TRUE(context != nullptr);
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  ComPtr<ID3D12Device> nativeDevice = gpu->device();
  ComPtr<ID3D12Fence> gate;
  auto gateResult = nativeDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
  auto dependency = SUCCEEDED(gateResult) ? D3D12Semaphore::MakeFrom(gpu, gate, 1) : nullptr;
  TextureDescriptor descriptor(1, 1, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::TEXTURE_BINDING);
  auto texture = gpu->createTexture(descriptor);
  auto buffer = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  auto encoder = gpu->createCommandEncoder();
  std::weak_ptr<Texture> submittedTexture = texture;
  const std::array<uint8_t, 4> pixels = {24, 48, 96, 255};
  auto result = CommandQueue::SubmitResult::Failed;
  if (dependency != nullptr && texture != nullptr && buffer != nullptr && encoder != nullptr) {
    auto queue = gpu->queue();
    queue->writeTexture(texture, Rect::MakeWH(1, 1), pixels.data(), pixels.size());
    if (encoder->copyTextureToBuffer(texture, Rect::MakeWH(1, 1), buffer, 0, 256)) {
      if (auto commands = encoder->finish()) {
        queue->waitSemaphore(std::move(dependency));
        result = queue->submit(std::move(commands));
      }
    }
  }
  device->unlock();
  encoder.reset();
  texture.reset();
  ASSERT_TRUE(gate != nullptr);
  ASSERT_TRUE(buffer != nullptr);
  if (result != CommandQueue::SubmitResult::Submitted) {
    gate->Signal(1);
    FAIL() << "Could not submit the gated upload and readback";
  }

  std::packaged_task<void(std::shared_ptr<D3D12Device>)> destroy(DestroyD3D12Device);
  auto completion = destroy.get_future();
  std::thread destroyer(std::move(destroy), std::move(device));
  auto destruction = completion.wait_for(std::chrono::seconds(3));
  if (destruction == std::future_status::ready) {
    EXPECT_FALSE(buffer->isReady());
    EXPECT_FALSE(submittedTexture.expired());
  }
  auto signalResult = gate->Signal(1);
  destroyer.join();

  ASSERT_EQ(destruction, std::future_status::ready);
  ASSERT_TRUE(SUCCEEDED(signalResult));
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while ((!buffer->isReady() || !submittedTexture.expired()) &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_TRUE(submittedTexture.expired()) << "Retirement did not reclaim the submitted texture";
  EXPECT_TRUE(SUCCEEDED(nativeDevice->GetDeviceRemovedReason()));
  auto data = static_cast<const uint8_t*>(buffer->map());
  ASSERT_TRUE(data != nullptr);
  EXPECT_EQ((std::array<uint8_t, 4>{data[0], data[1], data[2], data[3]}), pixels);
  buffer->unmap();
}

static std::shared_ptr<CommandBuffer> EncodeReadbackCopy(D3D12GPU* gpu,
                                                         std::shared_ptr<Texture> texture,
                                                         std::shared_ptr<GPUBuffer> buffer) {
  auto encoder = gpu->createCommandEncoder();
  if (encoder == nullptr) {
    return nullptr;
  }
  auto pass = encoder->beginRenderPass(RenderPassDescriptor(texture, LoadAction::Clear));
  if (pass == nullptr) {
    return nullptr;
  }
  pass->end();
  if (!encoder->copyTextureToBuffer(std::move(texture), Rect::MakeWH(1, 1), std::move(buffer), 0,
                                    256)) {
    return nullptr;
  }
  return encoder->finish();
}

TGFX_TEST(D3D12BackendTextureTest, AbandonedCopyInvalidatesReadbackFence) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  TextureDescriptor descriptor(1, 1, PixelFormat::RGBA_8888, false, 1,
                               TextureUsage::RENDER_ATTACHMENT);
  auto texture = gpu->createTexture(descriptor);
  auto buffer = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  ASSERT_TRUE(texture != nullptr);
  ASSERT_TRUE(buffer != nullptr);
  auto queue = gpu->queue();

  auto commands = EncodeReadbackCopy(gpu, texture, buffer);
  ASSERT_TRUE(commands != nullptr);
  ASSERT_EQ(queue->submit(std::move(commands)), CommandQueue::SubmitResult::Submitted);
  queue->waitUntilCompleted();
  ASSERT_TRUE(buffer->isReady());

  auto abandoned = EncodeReadbackCopy(gpu, texture, buffer);
  ASSERT_TRUE(abandoned != nullptr);
  abandoned.reset();
  EXPECT_FALSE(buffer->isReady());
  if (auto pixels = buffer->map()) {
    buffer->unmap();
    ADD_FAILURE() << "Readback was mapped after an abandoned copy";
  }
}

TGFX_TEST(D3D12BackendTextureTest, RejectMissingShaderModules) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  EXPECT_EQ(context->gpu()->createRenderPipeline({}), nullptr);
}

static constexpr char SCRATCH_TARGET_VERTEX_SHADER[] = R"(
float4 main(float2 inPosition : TEXCOORD0) : SV_Position {
  return float4(inPosition, 1.0, 1.0);
}
)";

static constexpr char SCRATCH_TARGET_FRAGMENT_SHADER[] = R"(
float4 main() : SV_Target0 {
  return float4(0.0, 1.0, 0.0, 1.0);
}
)";

struct QuadVertex {
  float x;
  float y;
};

static std::shared_ptr<RenderPipeline> CreateQuadPipeline(
    GPU* gpu, bool withDepthTest, const char* vertexSource = SCRATCH_TARGET_VERTEX_SHADER,
    const char* fragmentSource = SCRATCH_TARGET_FRAGMENT_SHADER, BindingLayout layout = {}) {
  ShaderModuleDescriptor vertexModule = {};
  vertexModule.format = ShaderCodeFormat::HLSL;
  vertexModule.code = vertexSource;
  vertexModule.stage = ShaderStage::Vertex;
  auto vertexShader = gpu->createShaderModule(vertexModule);
  if (vertexShader == nullptr) {
    return nullptr;
  }
  ShaderModuleDescriptor fragmentModule = {};
  fragmentModule.format = ShaderCodeFormat::HLSL;
  fragmentModule.code = fragmentSource;
  fragmentModule.stage = ShaderStage::Fragment;
  auto fragmentShader = gpu->createShaderModule(fragmentModule);
  if (fragmentShader == nullptr) {
    return nullptr;
  }
  RenderPipelineDescriptor descriptor = {};
  descriptor.layout = std::move(layout);
  Attribute position = {"inPosition", VertexFormat::Float2};
  VertexBufferLayout vertexLayout({position}, VertexStepMode::Vertex);
  descriptor.vertex.bufferLayouts = {vertexLayout};
  descriptor.vertex.module = vertexShader;
  descriptor.fragment.module = fragmentShader;
  PipelineColorAttachment colorAttachment = {};
  colorAttachment.blendEnable = false;
  descriptor.fragment.colorAttachments.push_back(colorAttachment);
  if (withDepthTest) {
    descriptor.depthStencil.format = PixelFormat::DEPTH24_STENCIL8;
    descriptor.depthStencil.depthCompare = CompareFunction::LessEqual;
    descriptor.depthStencil.depthWriteEnabled = false;
  }
  return gpu->createRenderPipeline(descriptor);
}

static std::shared_ptr<GPUBuffer> CreateFullScreenQuadBuffer(GPU* gpu) {
  constexpr QuadVertex quadVertices[] = {
      {-1.0f, -1.0f},
      {1.0f, -1.0f},
      {-1.0f, 1.0f},
      {1.0f, 1.0f},
  };
  auto vertexBuffer = gpu->createBuffer(sizeof(quadVertices), GPUBufferUsage::VERTEX);
  if (vertexBuffer == nullptr) {
    return nullptr;
  }
  auto* mappedVertices = static_cast<QuadVertex*>(vertexBuffer->map());
  if (mappedVertices == nullptr) {
    return nullptr;
  }
  memcpy(mappedVertices, quadVertices, sizeof(quadVertices));
  vertexBuffer->unmap();
  return vertexBuffer;
}

static std::array<uint8_t, 4> ReadMappedPixel(GPUBuffer* buffer) {
  auto pixels = static_cast<const uint8_t*>(buffer->map());
  std::array<uint8_t, 4> result = {};
  if (pixels != nullptr) {
    result = {pixels[0], pixels[1], pixels[2], pixels[3]};
    buffer->unmap();
  }
  return result;
}

TGFX_TEST(D3D12BackendTextureTest, RebindingOneTexturePreservesOtherStageVisibility) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  static constexpr char VERTEX_SHADER[] = R"(
Texture2D depthTexture : register(t0);
SamplerState depthSampler : register(s0);
float4 main(float2 inPosition : TEXCOORD0) : SV_Position {
  float depth = depthTexture.SampleLevel(depthSampler, float2(0.5, 0.5), 0).r;
  return float4(inPosition, depth, 1.0);
}
)";
  static constexpr char FRAGMENT_SHADER[] = R"(
Texture2D colorTexture : register(t1);
SamplerState colorSampler : register(s1);
float4 main() : SV_Target0 {
  return colorTexture.Sample(colorSampler, float2(0.5, 0.5));
}
)";
  // Sparse logical IDs still map to registers 0 and 1 in declaration order.
  constexpr unsigned depthBinding = 64;
  constexpr unsigned colorBinding = 32;
  BindingLayout layout = {};
  layout.textureSamplers = {{"depthTexture", depthBinding, ShaderVisibility::Vertex},
                            {"colorTexture", colorBinding, ShaderVisibility::Fragment}};
  auto pipeline = CreateQuadPipeline(gpu, false, VERTEX_SHADER, FRAGMENT_SHADER, std::move(layout));
  ASSERT_NE(pipeline, nullptr);
  auto vertices = CreateFullScreenQuadBuffer(gpu);
  ASSERT_NE(vertices, nullptr);
  TextureDescriptor descriptor(1, 1, PixelFormat::RGBA_8888);
  auto first = std::static_pointer_cast<D3D12Texture>(gpu->createTexture(descriptor));
  auto second = std::static_pointer_cast<D3D12Texture>(gpu->createTexture(descriptor));
  auto sampler = gpu->createSampler({});
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  ASSERT_NE(sampler, nullptr);
  descriptor.usage = TextureUsage::RENDER_ATTACHMENT;
  auto target = gpu->createTexture(descriptor);
  ASSERT_NE(target, nullptr);
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto pass = encoder->beginRenderPass(RenderPassDescriptor(target, LoadAction::Clear));
  ASSERT_NE(pass, nullptr);
  pass->setTexture(depthBinding, first, sampler);
  pass->setPipeline(pipeline);
  pass->setVertexBuffer(0, vertices);
  pass->setTexture(colorBinding, second, sampler);
  pass->draw(PrimitiveType::TriangleStrip, 4);
  EXPECT_EQ(first->currentState(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
  EXPECT_EQ(second->currentState(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

  // Keep the vertex slot bound while the fragment slot starts and stops sharing its texture.
  pass->setTexture(colorBinding, first, sampler);
  pass->draw(PrimitiveType::TriangleStrip, 4);
  EXPECT_EQ(first->currentState(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  pass->setTexture(colorBinding, second, sampler);
  pass->draw(PrimitiveType::TriangleStrip, 4);
  EXPECT_EQ(first->currentState(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
  pass->end();
  EXPECT_EQ(first->currentState(), D3D12_RESOURCE_STATE_COMMON);
  EXPECT_EQ(second->currentState(), D3D12_RESOURCE_STATE_COMMON);
  ASSERT_NE(encoder->finish(), nullptr);
}

TGFX_TEST(D3D12BackendTextureTest, ScratchRenderTargetsReusedAcrossPasses) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  ASSERT_TRUE(gpu != nullptr);

  TextureDescriptor colorDescriptor(1, 1, PixelFormat::RGBA_8888, false, 1,
                                    TextureUsage::RENDER_ATTACHMENT);
  auto color0 = gpu->createTexture(colorDescriptor);
  auto color1 = gpu->createTexture(colorDescriptor);
  ASSERT_TRUE(color0 != nullptr);
  ASSERT_TRUE(color1 != nullptr);
  TextureDescriptor depthDescriptor(1, 1, PixelFormat::DEPTH24_STENCIL8, false, 1,
                                    TextureUsage::RENDER_ATTACHMENT);
  auto depth0 = gpu->createTexture(depthDescriptor);
  auto depth1 = gpu->createTexture(depthDescriptor);
  ASSERT_TRUE(depth0 != nullptr);
  ASSERT_TRUE(depth1 != nullptr);

  auto pipeline = CreateQuadPipeline(gpu, true);
  ASSERT_TRUE(pipeline != nullptr);
  auto vertexBuffer = CreateFullScreenQuadBuffer(gpu);
  ASSERT_TRUE(vertexBuffer != nullptr);

  auto buffer0 = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  auto buffer1 = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  ASSERT_TRUE(buffer0 != nullptr);
  ASSERT_TRUE(buffer1 != nullptr);

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);

  // More passes than the former 512-slot RTV / DSV rings could hold in one command buffer.
  constexpr int PASS_COUNT = 520;
  for (int i = 0; i < PASS_COUNT; ++i) {
    bool useFirst = (i % 2) == 0;
    auto color = useFirst ? color0 : color1;
    auto depth = useFirst ? depth0 : depth1;
    RenderPassDescriptor descriptor(color, LoadAction::Clear, StoreAction::Store,
                                    useFirst ? PMColor::Red() : PMColor::Blue());
    descriptor.depthStencilAttachment = DepthStencilAttachment(
        depth, LoadAction::Clear, StoreAction::DontCare, useFirst ? 1.0f : 0.5f);
    auto pass = encoder->beginRenderPass(descriptor);
    ASSERT_TRUE(pass != nullptr) << "pass " << i;
    pass->setPipeline(pipeline);
    pass->setVertexBuffer(0, vertexBuffer);
    pass->draw(PrimitiveType::TriangleStrip, 4);
    pass->end();
  }

  ASSERT_TRUE(encoder->copyTextureToBuffer(color0, Rect::MakeWH(1, 1), buffer0, 0, 256));
  ASSERT_TRUE(encoder->copyTextureToBuffer(color1, Rect::MakeWH(1, 1), buffer1, 0, 256));
  auto commands = encoder->finish();
  ASSERT_TRUE(commands != nullptr);
  auto queue = gpu->queue();
  ASSERT_EQ(queue->submit(std::move(commands)), CommandQueue::SubmitResult::Submitted);
  queue->waitUntilCompleted();

  ASSERT_TRUE(buffer0->isReady());
  ASSERT_TRUE(buffer1->isReady());
  EXPECT_EQ(ReadMappedPixel(buffer0.get()), (std::array<uint8_t, 4>{0, 255, 0, 255}));
  EXPECT_EQ(ReadMappedPixel(buffer1.get()), (std::array<uint8_t, 4>{0, 0, 255, 255}));
}

TGFX_TEST(D3D12BackendTextureTest, ColorOnlyRenderTargetsReusedAcrossPasses) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto gpu = static_cast<D3D12GPU*>(context->gpu());
  ASSERT_TRUE(gpu != nullptr);

  TextureDescriptor colorDescriptor(1, 1, PixelFormat::RGBA_8888, false, 1,
                                    TextureUsage::RENDER_ATTACHMENT);
  auto color0 = gpu->createTexture(colorDescriptor);
  auto color1 = gpu->createTexture(colorDescriptor);
  ASSERT_TRUE(color0 != nullptr);
  ASSERT_TRUE(color1 != nullptr);

  auto pipeline = CreateQuadPipeline(gpu, false);
  ASSERT_TRUE(pipeline != nullptr);
  auto vertexBuffer = CreateFullScreenQuadBuffer(gpu);
  ASSERT_TRUE(vertexBuffer != nullptr);

  auto buffer0 = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  auto buffer1 = gpu->createBuffer(256, GPUBufferUsage::READBACK);
  ASSERT_TRUE(buffer0 != nullptr);
  ASSERT_TRUE(buffer1 != nullptr);

  auto encoder = gpu->createCommandEncoder();
  ASSERT_TRUE(encoder != nullptr);

  // More color-only passes than the former 4096-slot RTV ring could hold in one command buffer.
  constexpr int PASS_COUNT = 4100;
  for (int i = 0; i < PASS_COUNT; ++i) {
    bool useFirst = (i % 2) == 0;
    auto color = useFirst ? color0 : color1;
    RenderPassDescriptor descriptor(color, LoadAction::Clear, StoreAction::Store,
                                    useFirst ? PMColor::Red() : PMColor::Blue());
    auto pass = encoder->beginRenderPass(descriptor);
    ASSERT_TRUE(pass != nullptr) << "pass " << i;
    if (useFirst) {
      pass->setPipeline(pipeline);
      pass->setVertexBuffer(0, vertexBuffer);
      pass->draw(PrimitiveType::TriangleStrip, 4);
    }
    pass->end();
  }

  ASSERT_TRUE(encoder->copyTextureToBuffer(color0, Rect::MakeWH(1, 1), buffer0, 0, 256));
  ASSERT_TRUE(encoder->copyTextureToBuffer(color1, Rect::MakeWH(1, 1), buffer1, 0, 256));
  auto commands = encoder->finish();
  ASSERT_TRUE(commands != nullptr);
  auto queue = gpu->queue();
  ASSERT_EQ(queue->submit(std::move(commands)), CommandQueue::SubmitResult::Submitted);
  queue->waitUntilCompleted();

  ASSERT_TRUE(buffer0->isReady());
  ASSERT_TRUE(buffer1->isReady());
  EXPECT_EQ(ReadMappedPixel(buffer0.get()), (std::array<uint8_t, 4>{0, 255, 0, 255}));
  EXPECT_EQ(ReadMappedPixel(buffer1.get()), (std::array<uint8_t, 4>{0, 0, 255, 255}));
}

}  // namespace tgfx
