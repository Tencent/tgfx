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

// The CGL and CoreVideo import paths exist only in the macOS desktop GL build: the SwiftShader
// build runs on EGL, and no other platform ships these headers.
#if defined(__APPLE__) && !defined(TGFX_USE_SWIFTSHADER)
#define TGFX_TEST_HAS_CGL_IMPORT 1
#endif

#if defined(TGFX_TEST_HAS_CGL_IMPORT)
#include <CoreVideo/CoreVideo.h>
#include <OpenGL/CGLContext.h>
#include <OpenGL/CGLCurrent.h>
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <vector>
#include "core/utils/BlockAllocator.h"
#include "core/utils/PixelFormatUtil.h"
#include "gpu/DrawingManager.h"
#include "gpu/GlobalCache.h"
#include "gpu/ProgramInfo.h"
#include "gpu/ProxyProvider.h"
#include "gpu/opengl/GLCaps.h"
#include "gpu/opengl/GLFunctions.h"
#include "gpu/opengl/GLGPU.h"
#include "gpu/opengl/GLTexture.h"
#include "gpu/opengl/GLUtil.h"
#include "gpu/processors/AtlasTextGeometryProcessor.h"
#include "gpu/processors/ColorMatrixFragmentProcessor.h"
#include "gpu/processors/DeviceSpaceTextureEffect.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/resources/TextureView.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/ColorFilter.h"
#include "tgfx/core/Font.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Shader.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/Typeface.h"
#include "tgfx/gpu/opengl/GLDevice.h"
#include "utils/NativeShader.h"
#include "utils/TestUtils.h"
#ifdef TGFX_USE_SWIFTSHADER
#include "tgfx/gpu/opengl/egl/EGLDevice.h"
#endif
#if defined(TGFX_TEST_HAS_CGL_IMPORT)
#include "gpu/opengl/cgl/CGLHardwareTexture.h"
#include "tgfx/platform/HardwareBuffer.h"
#endif

namespace tgfx {

#ifdef TGFX_USE_SWIFTSHADER
TGFX_TEST_PRIVATE(DeviceLostTest, ResetRestoresHostEGLContext){TGFX_PRIVATE_ACCESS({
  auto host = GLDevice::Make();
  auto device = std::static_pointer_cast<EGLDevice>(GLDevice::Make());
  ASSERT_NE(host, nullptr);
  ASSERT_NE(device, nullptr);
  auto lostContext = device->lockContext();
  ASSERT_NE(lostContext, nullptr);
  auto surface = Surface::Make(lostContext, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->clear(Color::Red());
  ASSERT_TRUE(lostContext->flush());
  ASSERT_FALSE(lostContext->pendingDrawingBuffers.empty());
  device->unlock();
  ASSERT_NE(host->lockContext(), nullptr);
  auto context = eglGetCurrentContext();
  auto read = eglGetCurrentSurface(EGL_READ);
  auto draw = eglGetCurrentSurface(EGL_DRAW);
  device->graphicsResetStatus = GL_UNKNOWN_CONTEXT_RESET;
  device->notifyContextLost();
  EXPECT_EQ(device->lockContext(), nullptr);
  EXPECT_TRUE(lostContext->pendingDrawingBuffers.empty());
  EXPECT_EQ(device->lockContext(), nullptr);
  EXPECT_EQ(eglGetCurrentContext(), context);
  surface.reset();
  device.reset();
  EXPECT_EQ(eglGetCurrentContext(), context);
  EXPECT_EQ(eglGetCurrentSurface(EGL_READ), read);
  EXPECT_EQ(eglGetCurrentSurface(EGL_DRAW), draw);
  host->unlock();
})}
#endif

TGFX_TEST_PRIVATE(DeviceLostTest, DestroyIdleGLDeviceAfterLossNotification) {
  TGFX_PRIVATE_ACCESS({
    auto device = GLDevice::Make();
    if (device == nullptr) {
      GTEST_SKIP() << "OpenGL backend not available";
    }
    ASSERT_NE(device->lockContext(), nullptr);
    device->unlock();
    device->notifyContextLost();
    EXPECT_TRUE(device->isContextLost());
    // Destruction must claim the context's single owner before running the deferred cleanup.
    device.reset();
  })
}

namespace {
class ReleaseTestGPU final : public GLGPU {
 public:
  explicit ReleaseTestGPU(std::shared_ptr<GLInterface> gl) : GLGPU(std::move(gl)) {
  }

  std::vector<std::shared_ptr<Texture>> importHardwareTextures(HardwareBufferRef,
                                                               uint32_t) override {
    return {};
  }
};
}  // namespace

TGFX_TEST(DeviceLostTest, ReleasedGPURejectsNewWork) {
  ContextScope scope;
  ASSERT_NE(scope.getContext(), nullptr);
  auto gl = GLInterface::GetNative();
  ASSERT_NE(gl, nullptr);
  ReleaseTestGPU gpu(gl);
  auto encoder = gpu.createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto commands = encoder->finish();
  ASSERT_NE(commands, nullptr);
  gpu.releaseAll(false);
  gpu.processUnreferencedResources();
  EXPECT_EQ(gpu.createCommandEncoder(), nullptr);
  EXPECT_EQ(gpu.createBuffer(16, GPUBufferUsage::VERTEX), nullptr);
  EXPECT_EQ(gpu.createTexture({1, 1, PixelFormat::RGBA_8888}), nullptr);
  EXPECT_EQ(gpu.createSampler({}), nullptr);
  EXPECT_EQ(gpu.queue()->insertSemaphore(), nullptr);
  EXPECT_EQ(gpu.queue()->submit(commands), CommandQueue::SubmitResult::Failed);
  gpu.releaseAll(false);
}

// ==================== GL Utility Tests ====================

static size_t vendorIndex = 0;

std::vector<std::pair<std::string, GLVendor>> vendors = {
    {"ATI Technologies Inc.", GLVendor::ATI},
    {"ARM", GLVendor::ARM},
    {"NVIDIA Corporation", GLVendor::NVIDIA},
    {"Qualcomm", GLVendor::Qualcomm},
    {"Intel", GLVendor::Intel},
    {"Imagination Technologies", GLVendor::Imagination},
};
const unsigned char* glGetStringMock(unsigned name) {
  if (name == GL_VENDOR) {
    return reinterpret_cast<const unsigned char*>(vendors[vendorIndex].first.c_str());
  } else if (name == GL_VERSION) {
    if (vendorIndex != 0) {
      return reinterpret_cast<const unsigned char*>("3.2");
    } else {
      return reinterpret_cast<const unsigned char*>("5.0");
    }
  }
  return nullptr;
}

void getIntegervMock(unsigned pname, int* params) {
  if (pname == GL_MAX_TEXTURE_SIZE) {
    *params = 1024;
  }
}

void glGetInternalformativMock(unsigned target, unsigned, unsigned pname, int, int* params) {
  if (target != GL_RENDERBUFFER) {
    return;
  }
  if (pname == GL_NUM_SAMPLE_COUNTS) {
    *params = 2;
    return;
  }
  if (pname == GL_SAMPLES) {
    params[0] = 8;
    params[1] = 4;
  }
}

void glGetShaderPrecisionFormatMock(unsigned, unsigned, int* range, int* precision) {
  range[0] = 127;
  range[1] = 127;
  *precision = 32;
}

TGFX_TEST(GLRenderTest, GLVersion) {
  auto glVersion = GetGLVersion(nullptr);
  EXPECT_EQ(glVersion.majorVersion, -1);
  EXPECT_EQ(glVersion.minorVersion, -1);
  glVersion = GetGLVersion("");
  EXPECT_EQ(glVersion.majorVersion, -1);
  EXPECT_EQ(glVersion.minorVersion, -1);
  glVersion = GetGLVersion("2.1 Mesa 10.1.1");
  EXPECT_EQ(glVersion.majorVersion, 2);
  EXPECT_EQ(glVersion.minorVersion, 1);
  glVersion = GetGLVersion("3.1");
  EXPECT_EQ(glVersion.majorVersion, 3);
  EXPECT_EQ(glVersion.minorVersion, 1);
  glVersion = GetGLVersion("OpenGL ES 2.0 (WebGL 1.0 (OpenGL ES 2.0 Chromium))");
  EXPECT_EQ(glVersion.majorVersion, 1);
  EXPECT_EQ(glVersion.minorVersion, 0);
  glVersion = GetGLVersion("OpenGL ES-CM 1.1 Apple A8 GPU - 50.5.1");
  EXPECT_EQ(glVersion.majorVersion, 1);
  EXPECT_EQ(glVersion.minorVersion, 1);
  glVersion = GetGLVersion("OpenGL ES 2.0 Apple A8 GPU - 50.5.1");
  EXPECT_EQ(glVersion.majorVersion, 2);
  EXPECT_EQ(glVersion.minorVersion, 0);
}

TGFX_TEST(GLRenderTest, GLCaps) {
  {
    GLInfo info(glGetStringMock, nullptr, getIntegervMock, glGetInternalformativMock,
                glGetShaderPrecisionFormatMock);
    GLCaps caps(info);
    EXPECT_EQ(caps.vendor, vendors[vendorIndex].second);
    EXPECT_EQ(caps.standard, GLStandard::GL);
    EXPECT_TRUE(caps.multisampleDisableSupport);
    EXPECT_EQ(caps.getSampleCount(5, PixelFormat::RGBA_8888), 8);
    EXPECT_EQ(caps.getSampleCount(10, PixelFormat::RGBA_8888), 1);
    EXPECT_EQ(caps.getSampleCount(0, PixelFormat::RGBA_8888), 1);
    EXPECT_EQ(caps.getSampleCount(5, PixelFormat::ALPHA_8), 8);
  }
  {
    vendorIndex++;
    for (; vendorIndex < vendors.size(); ++vendorIndex) {
      GLInfo info(glGetStringMock, nullptr, getIntegervMock, glGetInternalformativMock,
                  glGetShaderPrecisionFormatMock);
      GLCaps caps(info);
      EXPECT_EQ(caps.vendor, vendors[vendorIndex].second);
    }
  }
}

// ==================== GL Image Tests ====================

static GLTextureInfo CreateRectangleTexture(Context* context, int width, int height) {
  auto gl = static_cast<GLGPU*>(context->gpu())->functions();
  GLTextureInfo glInfo = {};
  gl->genTextures(1, &(glInfo.id));
  if (glInfo.id == 0) {
    return {};
  }
  glInfo.target = GL_TEXTURE_RECTANGLE;
  gl->bindTexture(glInfo.target, glInfo.id);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  const auto& textureFormat = gpu->caps()->getTextureFormat(PixelFormat::RGBA_8888);
  gl->texImage2D(glInfo.target, 0, static_cast<int>(textureFormat.internalFormatTexImage), width,
                 height, 0, textureFormat.externalFormat, textureFormat.externalType, nullptr);
  return glInfo;
}

TGFX_TEST(GLRenderTest, AtlasProgramKeySeparatesTextureTargets) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  if (gpu->caps()->standard != GLStandard::GL) {
    GTEST_SKIP() << "Rectangle textures require desktop OpenGL";
  }
  auto target = RenderTargetProxy::Make(context, 4, 4, false);
  ASSERT_TRUE(target && target->getRenderTarget());
  auto provider = context->proxyProvider();
  auto texture = provider->createTextureProxy({}, 4, 4, PixelFormat::RGBA_8888);
  ASSERT_TRUE(texture && texture->getTextureView());
  auto info = CreateRectangleTexture(context, 4, 4);
  ASSERT_NE(info.id, 0u);
  auto rectangle =
      provider->wrapExternalTexture(BackendTexture(info, 4, 4), ImageOrigin::TopLeft, true);
  if (!rectangle) {
    gpu->functions()->deleteTextures(1, &info.id);
    FAIL() << "Failed to wrap rectangle texture";
  }
  auto allocator = context->drawingAllocator();
  auto gp2D =
      AtlasTextGeometryProcessor::Make(allocator, texture->getTextureView(), PMColor::White(), {});
  auto gpRect = AtlasTextGeometryProcessor::Make(allocator, rectangle->getTextureView(),
                                                 PMColor::White(), {});
  ASSERT_EQ(gp2D->textureAt(0)->type(), TextureType::TwoD);
  ASSERT_EQ(gpRect->textureAt(0)->type(), TextureType::Rectangle);
  auto rt = target->getRenderTarget();
  ProgramInfo info2D(rt.get(), gp2D.get(), {}, 0, nullptr, BlendMode::SrcOver);
  ProgramInfo infoRect(rt.get(), gpRect.get(), {}, 0, nullptr, BlendMode::SrcOver);
  EXPECT_NE(info2D.diagnosticProgramKey(), infoRect.diagnosticProgramKey());
  auto program2D = info2D.getProgram();
  auto programRect = infoRect.getProgram();
  ASSERT_TRUE(program2D && programRect);
  EXPECT_NE(program2D, programRect);
  EXPECT_EQ(program2D, info2D.getProgram());
  EXPECT_EQ(programRect, infoRect.getProgram());
}

TGFX_TEST(GLRenderTest, VaryingsAtDeviceLimit) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  ASSERT_EQ(context->backend(), Backend::OpenGL);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  int vectors = 0;
  if (gpu->caps()->standard == GLStandard::GL) {
    constexpr unsigned MAX_VERTEX_OUTPUT_COMPONENTS = 0x9122;
    constexpr unsigned MAX_FRAGMENT_INPUT_COMPONENTS = 0x9125;
    int outputs = 0;
    int inputs = 0;
    gpu->functions()->getIntegerv(MAX_VERTEX_OUTPUT_COMPONENTS, &outputs);
    gpu->functions()->getIntegerv(MAX_FRAGMENT_INPUT_COMPONENTS, &inputs);
    vectors = std::min(outputs, inputs) / 4;
  } else {
    gpu->functions()->getIntegerv(GL_MAX_VARYING_VECTORS, &vectors);
  }
  ASSERT_GT(vectors, 0);
  // This SwiftShader release reports 32 vectors but links at most 30 active vec4 array elements.
  const auto* info = gpu->info();
  if (info->renderer == "Google SwiftShader" &&
      info->version == "OpenGL ES 3.0 SwiftShader 4.1.0.7") {
    ASSERT_EQ(vectors, 32);
    vectors = 30;
  }
  const auto array = "vec4 values[" + std::to_string(vectors) + "];\n";
  std::string vertex = "in vec4 position; out " + array + "void main() { gl_Position = position;";
  std::string fragment = "out vec4 color; in " + array + "void main() { color = vec4(0.0);";
  for (int i = 0; i < vectors; ++i) {
    const auto value = "values[" + std::to_string(i) + "]";
    vertex += value + " = sin(position + " + std::to_string(i) + ".0);";
    fragment += "color += " + value + ";";
  }
  vertex += "}";
  fragment += "}";
  NativeShaderStage vs = {};
  NativeShaderStage fs = {};
  vs.glsl = vertex.c_str();
  fs.glsl = fragment.c_str();
  RenderPipelineDescriptor descriptor = {};
  ASSERT_TRUE(CreateNativeShaderModules(gpu, vs, fs, &descriptor.vertex.module,
                                        &descriptor.fragment.module));
  descriptor.vertex.bufferLayouts = {VertexBufferLayout({{"position", VertexFormat::Float4}})};
  descriptor.fragment.colorAttachments.push_back({});
  EXPECT_NE(gpu->createRenderPipeline(descriptor), nullptr);
}

#if defined(TGFX_TEST_HAS_CGL_IMPORT)
namespace {
struct HardwareImportTestResources {
  explicit HardwareImportTestResources(GLGPU* gpu) : gpu(gpu), gl(gpu->functions()) {
  }
  ~HardwareImportTestResources() {
    gl->bindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    gl->deleteBuffers(1, &unpackBuffer);
    gl->deleteFramebuffers(2, framebuffers.data());
    gl->deleteTextures(1, &rectangle);
    if (buffer != nullptr) {
      HardwareBufferRelease(buffer);
    }
    gpu->resetGLState();
  }
  GLGPU* gpu;
  const GLFunctions* gl;
  HardwareBufferRef buffer = nullptr;
  std::array<unsigned, 2> framebuffers = {};
  unsigned rectangle = 0;
  unsigned unpackBuffer = 0;
};

}  // namespace

// Measures the two image import paths on desktop OpenGL: the IOSurface zero-copy import
// (CVOpenGLTextureCache, produces GL_TEXTURE_RECTANGLE) versus a plain GL_TEXTURE_2D upload
// (genTextures + texImage2D + glFinish). Each round creates and releases a fresh texture like a
// real image decode would; the pixel source is a single pre-filled buffer so only the import cost
// is measured. Desktop-only: the CGL/CVOpenGL symbols do not exist in SwiftShader's EGL build.
TGFX_TEST(GLRenderTest, TextureImportBenchmark) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  ASSERT_EQ(context->backend(), Backend::OpenGL);
  auto gl = static_cast<GLGPU*>(context->gpu())->functions();
  const std::pair<int, int> sizes[] = {{512, 512}, {1080, 1920}};
  const int rounds = 50;
  for (const auto& size : sizes) {
    const int width = size.first;
    const int height = size.second;
    auto byteCount = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
    auto pixels = std::vector<uint8_t>(byteCount, 0x7f);
    // Zero-copy path: CVPixelBuffer (IOSurface) -> CVOpenGLTextureCache -> RECTANGLE texture.
    CVPixelBufferRef pixelBuffer = nullptr;
    // An empty IOSurface properties dictionary mirrors HardwareBuffer.mm: the pixel buffer
    // allocates with a default IOSurface backing, which is what the zero-copy import needs.
    auto emptySurfaceProps =
        CFDictionaryCreate(kCFAllocatorDefault, nullptr, nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
                           &kCFTypeDictionaryValueCallBacks);
    const void* optionKeys[] = {kCVPixelBufferIOSurfacePropertiesKey};
    const void* optionValues[] = {emptySurfaceProps};
    auto options =
        CFDictionaryCreate(kCFAllocatorDefault, optionKeys, optionValues, 1,
                           &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFRelease(emptySurfaceProps);
    EXPECT_EQ(static_cast<int>(CVPixelBufferCreate(
                  kCFAllocatorDefault, static_cast<size_t>(width), static_cast<size_t>(height),
                  kCVPixelFormatType_32BGRA, options, &pixelBuffer)),
              static_cast<int>(kCVReturnSuccess));
    CFRelease(options);
    CVOpenGLTextureCacheRef textureCache = nullptr;
    auto cglContext = CGLGetCurrentContext();
    ASSERT_NE(cglContext, nullptr);
    auto cglPixelFormat = CGLGetPixelFormat(cglContext);
    ASSERT_NE(cglPixelFormat, nullptr);
    EXPECT_EQ(static_cast<int>(CVOpenGLTextureCacheCreate(kCFAllocatorDefault, nullptr, cglContext,
                                                          cglPixelFormat, nullptr, &textureCache)),
              static_cast<int>(kCVReturnSuccess));
    CVOpenGLTextureRef adopted = nullptr;
    // Warm up both paths once so first-touch allocations do not skew the averages.
    EXPECT_EQ(static_cast<int>(CVOpenGLTextureCacheCreateTextureFromImage(
                  kCFAllocatorDefault, textureCache, pixelBuffer, nullptr, &adopted)),
              static_cast<int>(kCVReturnSuccess));
    CVOpenGLTextureRelease(adopted);
    unsigned warmup = 0;
    gl->genTextures(1, &warmup);
    gl->bindTexture(GL_TEXTURE_2D, warmup);
    const auto& format =
        static_cast<GLGPU*>(context->gpu())->caps()->getTextureFormat(PixelFormat::RGBA_8888);
    gl->texImage2D(GL_TEXTURE_2D, 0, static_cast<int>(format.internalFormatTexImage), width, height,
                   0, format.externalFormat, format.externalType, pixels.data());
    gl->deleteTextures(1, &warmup);

    auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < rounds; ++i) {
      CVOpenGLTextureRef texture = nullptr;
      CVOpenGLTextureCacheCreateTextureFromImage(kCFAllocatorDefault, textureCache, pixelBuffer,
                                                 nullptr, &texture);
      CVOpenGLTextureRelease(texture);
    }
    gl->finish();
    auto zeroCopyMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count() /
        rounds;

    start = std::chrono::steady_clock::now();
    for (int i = 0; i < rounds; ++i) {
      unsigned id = 0;
      gl->genTextures(1, &id);
      gl->bindTexture(GL_TEXTURE_2D, id);
      gl->texImage2D(GL_TEXTURE_2D, 0, static_cast<int>(format.internalFormatTexImage), width,
                     height, 0, format.externalFormat, format.externalType, pixels.data());
      gl->deleteTextures(1, &id);
    }
    gl->finish();
    auto uploadMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count() /
        rounds;

    // BGRA is the native Apple GPU layout; this variant isolates how much of the RGBA upload cost
    // is the driver's CPU-side format conversion rather than the transfer itself.
    const auto& bgraFormat =
        static_cast<GLGPU*>(context->gpu())->caps()->getTextureFormat(PixelFormat::BGRA_8888);
    start = std::chrono::steady_clock::now();
    for (int i = 0; i < rounds; ++i) {
      unsigned id = 0;
      gl->genTextures(1, &id);
      gl->bindTexture(GL_TEXTURE_2D, id);
      gl->texImage2D(GL_TEXTURE_2D, 0, static_cast<int>(bgraFormat.internalFormatTexImage), width,
                     height, 0, bgraFormat.externalFormat, bgraFormat.externalType, pixels.data());
      gl->deleteTextures(1, &id);
    }
    gl->finish();
    auto uploadBgraMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count() /
        rounds;

    // Same upload without the per-round glFinish: measures the CPU-side submission cost only,
    // separating the driver's synchronous transfer work from the deferred GPU work.
    start = std::chrono::steady_clock::now();
    for (int i = 0; i < rounds; ++i) {
      unsigned id = 0;
      gl->genTextures(1, &id);
      gl->bindTexture(GL_TEXTURE_2D, id);
      gl->texImage2D(GL_TEXTURE_2D, 0, static_cast<int>(format.internalFormatTexImage), width,
                     height, 0, format.externalFormat, format.externalType, pixels.data());
      gl->deleteTextures(1, &id);
    }
    auto submitOnlyMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
            .count() /
        rounds;
    gl->finish();

    LOGI(
        "[Benchmark] %dx%d zeroCopyImport=%.3fms uploadRGBA=%.3fms uploadBGRA=%.3fms "
        "submitOnly=%.3fms",
        width, height, zeroCopyMs, uploadMs, uploadBgraMs, submitOnlyMs);
    CVOpenGLTextureCacheRelease(textureCache);
    CVPixelBufferRelease(pixelBuffer);
  }
}
#endif  // defined(TGFX_TEST_HAS_CGL_IMPORT)

TGFX_TEST(GLRenderTest, InvalidShaderReturnsNull) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  ShaderModuleDescriptor descriptor = {};
  descriptor.stage = ShaderStage::Vertex;
  descriptor.code =
      GLSLPrologue(context->gpu()) + "//" + std::string(1100, 'x') + "\ninvalid shader";
  EXPECT_EQ(context->gpu()->createShaderModule(descriptor), nullptr);
}

TGFX_TEST(GLRenderTest, BindTextureActivatesItsUnitOnCacheHit) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  auto gl = gpu->interface->_functions.get();
  TextureDescriptor descriptor = {16,    16, PixelFormat::RGBA_8888,
                                  false, 1,  TextureUsage::TEXTURE_BINDING};
  auto first = gpu->createTexture(descriptor);
  auto second = gpu->createTexture(descriptor);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  auto firstTexture = static_cast<GLTexture*>(first.get());
  auto secondTexture = static_cast<GLTexture*>(second.get());
  auto state = gpu->state();
  state->bindTexture(firstTexture, 0);
  state->bindTexture(secondTexture, 1);
  state->bindTexture(firstTexture, 0);
  int activeUnit = -1;
  gl->getIntegerv(GL_ACTIVE_TEXTURE, &activeUnit);
  EXPECT_EQ(activeUnit, static_cast<int>(GL_TEXTURE0));
  int boundID = 0;
  gl->getIntegerv(GL_TEXTURE_BINDING_2D, &boundID);
  EXPECT_EQ(boundID, static_cast<int>(firstTexture->textureID()));
  state->bindTexture(secondTexture, 1);
  gl->getIntegerv(GL_ACTIVE_TEXTURE, &activeUnit);
  EXPECT_EQ(activeUnit, static_cast<int>(GL_TEXTURE1));
  gl->getIntegerv(GL_TEXTURE_BINDING_2D, &boundID);
  EXPECT_EQ(boundID, static_cast<int>(secondTexture->textureID()));
}

// The prologue belongs to the context: an OpenGL ES context (the SwiftShader CI job) rejects a
// desktop directive and needs a default float precision, while a desktop context rejects an ES
// directive. The bodies below are valid GLSL for both, so the shared native-shader helper decides
// which lines precede them.
static std::string WithContextPrologue(Context* context, const std::string& body,
                                       const char* desktopVersion = nullptr) {
  return GLSLPrologue(context->gpu(), desktopVersion) + body;
}

static RenderPipelineDescriptor MakeGLTestPipelineDescriptor(GPU* gpu, const std::string& vertex,
                                                             const std::string& fragment) {
  RenderPipelineDescriptor desc = {};
  auto prologue = GLSLPrologue(gpu);
  desc.vertex.module = gpu->createShaderModule({prologue + vertex, ShaderStage::Vertex});
  desc.vertex.bufferLayouts = {VertexBufferLayout({{"position", VertexFormat::Float2}})};
  desc.fragment.module = gpu->createShaderModule({prologue + fragment, ShaderStage::Fragment});
  desc.fragment.colorAttachments.emplace_back();
  return desc;
}

static std::shared_ptr<GPUBuffer> MakeGLQuadBuffer(GPU* gpu) {
  const float vertices[] = {-1, -1, 1, -1, -1, 1, 1, 1};
  auto buffer = gpu->createBuffer(sizeof(vertices), GPUBufferUsage::VERTEX);
  if (!buffer) return nullptr;
  auto data = buffer->map();
  if (!data) return nullptr;
  std::memcpy(data, vertices, sizeof(vertices));
  buffer->unmap();
  return buffer;
}

static std::shared_ptr<Texture> MakeGLTestTarget(GPU* gpu) {
  return gpu->createTexture(
      TextureDescriptor(4, 4, PixelFormat::RGBA_8888, false, 1,
                        TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING));
}

static void CheckGLTestRow(Context* context, const std::shared_ptr<Texture>& target,
                           const std::array<uint32_t, 4>& expected) {
  auto surface = Surface::MakeFrom(context, target->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_NE(surface, nullptr);
  auto info = ImageInfo::Make(4, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  std::array<uint32_t, 4> pixels = {};
  ASSERT_TRUE(surface->readPixels(info, pixels.data(), 0, 2));
  EXPECT_EQ(pixels, expected);
}

static constexpr char QUAD_VERTEX[] = R"(
in vec2 position;
void main() { gl_Position = vec4(position, 0.0, 1.0); }
)";

TGFX_TEST(GLRenderTest, SeparateSamplersForSharedTexture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  auto desc = MakeGLTestPipelineDescriptor(gpu, QUAD_VERTEX, R"(
uniform sampler2D firstImage;
uniform sampler2D secondImage;
out vec4 color;
void main() {
  vec2 uv = vec2(0.375, 0.5);
  float a = textureLod(firstImage, uv, 0.0).b;
  float b = textureLod(secondImage, uv, 0.0).b;
  color = vec4(step(0.1, a), step(0.1, b), 0.0, 1.0);
}
)");
  desc.layout.textureSamplers.emplace_back("firstImage", 0, ShaderVisibility::Fragment);
  desc.layout.textureSamplers.emplace_back("secondImage", 1, ShaderVisibility::Fragment);
  auto pipeline = gpu->createRenderPipeline(desc);
  std::reverse(desc.layout.textureSamplers.begin(), desc.layout.textureSamplers.end());
  auto reversed = gpu->createRenderPipeline(desc);
  auto vertices = MakeGLQuadBuffer(gpu);
  auto a = gpu->createTexture(TextureDescriptor(2, 1, PixelFormat::RGBA_8888));
  auto b = gpu->createTexture(TextureDescriptor(2, 1, PixelFormat::RGBA_8888));
  ASSERT_TRUE(pipeline && reversed && vertices && a && b);
  const uint8_t pixels[] = {255, 0, 0, 255, 0, 0, 255, 255};
  gpu->queue()->writeTexture(a, Rect::MakeWH(2, 1), pixels, sizeof(pixels));
  gpu->queue()->writeTexture(b, Rect::MakeWH(2, 1), pixels, sizeof(pixels));
  SamplerDescriptor sampler = {};
  sampler.mipmapMode = MipmapMode::Linear;
  auto nearest = gpu->createSampler(sampler);
  sampler.minFilter = sampler.magFilter = FilterMode::Linear;
  auto linear = gpu->createSampler(sampler);
  ASSERT_TRUE(nearest && linear);
  auto draw = [&](bool reverseOrder) {
    auto target = MakeGLTestTarget(gpu);
    auto encoder = gpu->createCommandEncoder();
    ASSERT_TRUE(target && encoder);
    auto pass = encoder->beginRenderPass(RenderPassDescriptor(
        target, LoadAction::Clear, StoreAction::Store, PMColor::Transparent()));
    ASSERT_NE(pass, nullptr);
    pass->setPipeline(pipeline);
    pass->setVertexBuffer(0, vertices);
    if (!reverseOrder) pass->setTexture(0, a, nearest);
    pass->setTexture(1, b, linear);
    if (reverseOrder) pass->setTexture(0, a, nearest);
    for (int x = 0; x < 4; ++x) {
      pass->setScissorRect(x, 0, 1, 4);
      if (x == 1) pass->setTexture(0, b, nearest);
      if (x == 2) pass->setPipeline(reversed);
      if (x == 3) pass->setTexture(0, b, linear);
      pass->draw(PrimitiveType::TriangleStrip, 4);
    }
    pass->end();
    ASSERT_EQ(gpu->queue()->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
    gpu->queue()->waitUntilCompleted();
    // At u=0.375 only linear filtering sees blue. A legacy context must skip conflicting draws.
    uint32_t shared = gpu->state()->supportsSamplerObjects() ? 0xFF00FF00 : 0;
    CheckGLTestRow(context, target, {0xFF00FF00, shared, shared, 0xFF00FFFF});
  };
  draw(false);
  draw(true);
#ifdef TGFX_TEST_ACCESS_PRIVATE
  if (gpu->state()->supportsSamplerObjects()) {
    auto units = std::move(gpu->state()->samplerUnits);
    gpu->state()->samplerUnits.clear();
    draw(false);
    draw(true);
    gpu->state()->samplerUnits = std::move(units);
  }
#endif
}

TGFX_TEST(GLRenderTest, ClearAndRestoreSamplerBinding) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  auto state = gpu->state();
  if (!state->supportsSamplerObjects()) GTEST_SKIP();
  auto texture = gpu->createTexture(TextureDescriptor(2, 1, PixelFormat::RGBA_8888));
  ASSERT_NE(texture, nullptr);
  auto gl = gpu->functions();
  unsigned previous = 0;
  gl->genSamplers(1, &previous);
  ASSERT_NE(previous, 0u);
  gl->bindSampler(0, previous);
  auto current = [gl]() {
    int id = 0;
    gl->getIntegerv(GL_SAMPLER_BINDING, &id);
    return static_cast<unsigned>(id);
  };
  GLSampler sampler(GL_REPEAT, GL_MIRRORED_REPEAT, GL_LINEAR, GL_LINEAR);
  EXPECT_TRUE(state->bindTexture(static_cast<GLTexture*>(texture.get()), 0));
  EXPECT_TRUE(state->bindSampler(0, &sampler));
  auto first = current();
  EXPECT_NE(first, previous);
  EXPECT_NE(first, 0u);
  EXPECT_TRUE(state->bindSampler(0, nullptr));
  EXPECT_EQ(current(), 0u);
  EXPECT_TRUE(state->bindSampler(0, &sampler));
  EXPECT_EQ(current(), first);
  gpu->resetGLState();
  EXPECT_EQ(current(), previous);
  gl->deleteSamplers(1, &previous);
}

TGFX_TEST(GLRenderTest, RestrictedTextureSamplerParameters) {
  TextureDescriptor desc(2, 2, PixelFormat::RGBA_8888, true);
  GLSampler sampler(GL_REPEAT, GL_MIRRORED_REPEAT, GL_LINEAR_MIPMAP_LINEAR, GL_NEAREST);
  for (int target : {GL_TEXTURE_RECTANGLE, GL_TEXTURE_EXTERNAL_OES}) {
    GLTexture texture(desc, static_cast<unsigned>(target), 0);
    auto effective = texture.effectiveSampler(sampler);
    EXPECT_EQ(effective.wrapS(), GL_CLAMP_TO_EDGE);
    EXPECT_EQ(effective.wrapT(), GL_CLAMP_TO_EDGE);
    EXPECT_EQ(effective.minFilter(), GL_LINEAR);
    EXPECT_EQ(effective.magFilter(), GL_NEAREST);
  }
}

#ifdef TGFX_TEST_ACCESS_PRIVATE
namespace {
// Record the draw commands instead of running a feedback loop on a driver without barriers.
struct ScopedFeedbackTrace {
  explicit ScopedFeedbackTrace(GLGPU* gpu)
      : gl(gpu->interface->_functions.get()), features(&gpu->interface->_caps->_features),
        saved(*gl), supported(features->textureBarrier) {
    calls.clear();
    features->textureBarrier = true;
    gl->textureBarrier = Barrier;
    gl->drawArrays = Draw;
    gl->drawElements = DrawIndexed;
  }

  ~ScopedFeedbackTrace() {
    *gl = saved;
    features->textureBarrier = supported;
  }

  static void GL_FUNCTION_TYPE Barrier() {
    calls += 'B';
  }

  static void GL_FUNCTION_TYPE Draw(unsigned, int, int) {
    calls += 'D';
  }

  static void GL_FUNCTION_TYPE DrawIndexed(unsigned, int, unsigned, const void*) {
    calls += 'I';
  }

  GLFunctions* gl;
  GPUFeatures* features;
  GLFunctions saved;
  bool supported;
  static inline std::string calls;
};
}  // namespace

TGFX_TEST(GLRenderTest, AttachmentFeedbackNeedsABarrierBeforeEveryDraw) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  auto desc = MakeGLTestPipelineDescriptor(gpu, QUAD_VERTEX, R"(
uniform sampler2D image;
out vec4 color;
void main() { color = texelFetch(image, ivec2(gl_FragCoord.xy), 0); }
)");
  desc.layout.textureSamplers.emplace_back("image", 0, ShaderVisibility::Fragment);
  auto pipeline = gpu->createRenderPipeline(desc);
  auto vertices = MakeGLQuadBuffer(gpu);
  auto indices = gpu->createBuffer(4 * sizeof(uint16_t), GPUBufferUsage::INDEX);
  auto target = MakeGLTestTarget(gpu);
  auto other = MakeGLTestTarget(gpu);
  auto sampler = gpu->createSampler({});
  ASSERT_TRUE(pipeline && vertices && indices && target && other && sampler);
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto pass =
      encoder->beginRenderPass(RenderPassDescriptor(target, LoadAction::Clear, StoreAction::Store));
  ASSERT_NE(pass, nullptr);
  pass->setPipeline(pipeline);
  pass->setVertexBuffer(0, vertices);
  pass->setIndexBuffer(indices);
  pass->setTexture(0, target, sampler);
  {
    ScopedFeedbackTrace trace(gpu);
    pass->draw(PrimitiveType::TriangleStrip, 4);
    pass->draw(PrimitiveType::TriangleStrip, 4);
    pass->drawIndexed(PrimitiveType::TriangleStrip, 4);
    pass->setTexture(0, other, sampler);
    pass->draw(PrimitiveType::TriangleStrip, 4);
    EXPECT_EQ(ScopedFeedbackTrace::calls, "BDBDBID");
  }
  pass->end();
}
#endif

TGFX_TEST(GLRenderTest, TextureUploadsPreservePassBindings) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  auto desc = MakeGLTestPipelineDescriptor(gpu, QUAD_VERTEX, R"(
uniform sampler2D image;
out vec4 color;
void main() { color = texture(image, vec2(0.5)); }
)");
  desc.layout.textureSamplers.emplace_back("image", 0, ShaderVisibility::Fragment);
  auto pipeline = gpu->createRenderPipeline(desc);
  auto vertices = MakeGLQuadBuffer(gpu);
  auto target = MakeGLTestTarget(gpu);
  TextureDescriptor one(1, 1, PixelFormat::RGBA_8888);
  auto source = gpu->createTexture(one);
  auto other = gpu->createTexture(one);
  auto sampler = gpu->createSampler({});
  ASSERT_TRUE(pipeline && vertices && target && source && other && sampler);
  const uint32_t red = 0xFF0000FF;
  const uint32_t blue = 0xFFFF0000;
  auto pixel = Rect::MakeWH(1, 1);
  gpu->queue()->writeTexture(source, pixel, &red, sizeof(red));
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto pass =
      encoder->beginRenderPass(RenderPassDescriptor(target, LoadAction::Clear, StoreAction::Store));
  ASSERT_NE(pass, nullptr);
  pass->setPipeline(pipeline);
  pass->setVertexBuffer(0, vertices);
  pass->setTexture(0, source, sampler);
  pass->setScissorRect(0, 0, 1, 4);
  pass->draw(PrimitiveType::TriangleStrip, 4);
  gpu->queue()->writeTexture(other, pixel, &blue, sizeof(blue));
  pass->setScissorRect(1, 0, 1, 4);
  pass->draw(PrimitiveType::TriangleStrip, 4);
  auto another = gpu->createTexture(one);
  ASSERT_NE(another, nullptr);
  gpu->queue()->writeTexture(another, pixel, &blue, sizeof(blue));
  pass->setScissorRect(2, 0, 2, 4);
  pass->draw(PrimitiveType::TriangleStrip, 4);
  pass->end();
  ASSERT_EQ(gpu->queue()->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
  gpu->queue()->waitUntilCompleted();
  CheckGLTestRow(context, target, {red, red, red, red});
}

TGFX_TEST(GLRenderTest, PipelineCreationPreservesTheCurrentDraw) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  auto first = MakeGLTestPipelineDescriptor(
      gpu, QUAD_VERTEX, "out vec4 color; void main() { color = vec4(1.0, 0.0, 0.0, 1.0); }");
  auto second = MakeGLTestPipelineDescriptor(gpu, QUAD_VERTEX, R"(
uniform sampler2D image;
out vec4 color;
void main() { color = texture(image, vec2(0.5)); }
)");
  second.layout.textureSamplers.emplace_back("image", 0, ShaderVisibility::Fragment);
  auto pipeline = gpu->createRenderPipeline(first);
  auto vertices = MakeGLQuadBuffer(gpu);
  auto target = MakeGLTestTarget(gpu);
  ASSERT_TRUE(pipeline && vertices && target && second.fragment.module);
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto pass =
      encoder->beginRenderPass(RenderPassDescriptor(target, LoadAction::Clear, StoreAction::Store));
  ASSERT_NE(pass, nullptr);
  pass->setPipeline(pipeline);
  pass->setVertexBuffer(0, vertices);
  pass->setScissorRect(0, 0, 1, 4);
  pass->draw(PrimitiveType::TriangleStrip, 4);
  auto unused = gpu->createRenderPipeline(second);
  ASSERT_NE(unused, nullptr);
  pass->setScissorRect(1, 0, 1, 4);
  pass->draw(PrimitiveType::TriangleStrip, 4);
  second.layout.textureSamplers.emplace_back("image", 1, ShaderVisibility::Fragment);
  EXPECT_EQ(gpu->createRenderPipeline(second), nullptr);
  pass->setPipeline(pipeline);
  pass->setScissorRect(2, 0, 2, 4);
  pass->draw(PrimitiveType::TriangleStrip, 4);
  pass->end();
  ASSERT_EQ(gpu->queue()->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
  gpu->queue()->waitUntilCompleted();
  CheckGLTestRow(context, target, {0xFF0000FF, 0xFF0000FF, 0xFF0000FF, 0xFF0000FF});
}

TGFX_TEST(GLRenderTest, UsesCombinedTextureUnitsAcrossStages) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  const int count = gpu->limits()->maxSamplersPerShaderStage;
  if (gpu->caps()->maxCombinedTextureUnits <= count) GTEST_SKIP();
  const std::string vertex = R"(
in vec2 position;
uniform sampler2D vertexImage;
out vec4 vertexColor;
void main() {
  vertexColor = textureLod(vertexImage, vec2(0.5), 0.0);
  gl_Position = vec4(position, 0.0, 1.0);
}
)";
  std::string fragment = "in vec4 vertexColor; out vec4 color;\n";
  std::string body = "void main() { color = vertexColor;\n";
  BindingLayout layout;
  layout.textureSamplers.emplace_back("vertexImage", 0, ShaderVisibility::Vertex);
  for (int i = 1; i <= count; ++i) {
    const auto name = "image" + std::to_string(i);
    fragment += "uniform sampler2D " + name + ";\n";
    body += "color += texture(" + name + ", vec2(0.5));\n";
    layout.textureSamplers.emplace_back(name, i, ShaderVisibility::Fragment);
  }
  auto desc = MakeGLTestPipelineDescriptor(gpu, vertex, fragment + body + "}");
  desc.layout = std::move(layout);
  auto pipeline = gpu->createRenderPipeline(desc);
  auto vertices = MakeGLQuadBuffer(gpu);
  auto target = MakeGLTestTarget(gpu);
  auto sampler = gpu->createSampler({});
  ASSERT_TRUE(pipeline && vertices && target && sampler);
  std::array<std::shared_ptr<Texture>, 3> images;
  const uint32_t colors[] = {0xFF0000FF, 0, 0xFFFF0000};
  for (size_t i = 0; i < images.size(); ++i) {
    images[i] = gpu->createTexture(TextureDescriptor(1, 1, PixelFormat::RGBA_8888));
    ASSERT_NE(images[i], nullptr);
    gpu->queue()->writeTexture(images[i], Rect::MakeWH(1, 1), &colors[i], 4);
  }
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  auto pass =
      encoder->beginRenderPass(RenderPassDescriptor(target, LoadAction::Clear, StoreAction::Store));
  ASSERT_NE(pass, nullptr);
  pass->setPipeline(pipeline);
  pass->setVertexBuffer(0, vertices);
  pass->setTexture(0, images[0], sampler);
  for (int i = 1; i <= count; ++i) {
    pass->setTexture(static_cast<unsigned>(i), images[i == count ? 2 : 1], sampler);
  }
  pass->draw(PrimitiveType::TriangleStrip, 4);
  pass->end();
  ASSERT_EQ(gpu->queue()->submit(encoder->finish()), CommandQueue::SubmitResult::Submitted);
  gpu->queue()->waitUntilCompleted();
  CheckGLTestRow(context, target, {0xFFFF00FF, 0xFFFF00FF, 0xFFFF00FF, 0xFFFF00FF});
}

static void CheckExplicitAttributeLocation(bool useMetadata) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  ASSERT_NE(gpu, nullptr);

  ShaderModuleDescriptor vertexDescriptor = {};
  vertexDescriptor.stage = ShaderStage::Vertex;
  if (useMetadata) {
    vertexDescriptor.code =
        WithContextPrologue(context,
                            "in vec2 shaderPosition;\n"
                            "void main() { gl_Position = vec4(shaderPosition, 0.0, 1.0); }\n");
    vertexDescriptor.glAttributeNames.emplace(3u, "shaderPosition");
  } else {
    vertexDescriptor.code =
        WithContextPrologue(context,
                            "layout(location = 3) in vec2 shaderPosition;\n"
                            "void main() { gl_Position = vec4(shaderPosition, 0.0, 1.0); }\n",
                            "#version 410");
  }
  auto vertexModule = gpu->createShaderModule(vertexDescriptor);
  ASSERT_NE(vertexModule, nullptr);

  ShaderModuleDescriptor fragmentDescriptor = {};
  fragmentDescriptor.stage = ShaderStage::Fragment;
  fragmentDescriptor.code =
      WithContextPrologue(context,
                          "out vec4 fragmentColor;\n"
                          "void main() { fragmentColor = vec4(0.0, 1.0, 0.0, 1.0); }\n",
                          useMetadata ? "#version 150" : "#version 410");
  auto fragmentModule = gpu->createShaderModule(fragmentDescriptor);
  ASSERT_NE(fragmentModule, nullptr);

  RenderPipelineDescriptor pipelineDescriptor = {};
  VertexBufferLayout vertexLayout({{"cpuPosition", VertexFormat::Float2}});
  vertexLayout.shaderLocations = {4};
  pipelineDescriptor.vertex.bufferLayouts = {vertexLayout};
  pipelineDescriptor.vertex.module = vertexModule;
  pipelineDescriptor.fragment.module = fragmentModule;
  pipelineDescriptor.fragment.colorAttachments.push_back({});
  EXPECT_EQ(gpu->createRenderPipeline(pipelineDescriptor), nullptr);
  pipelineDescriptor.vertex.bufferLayouts[0].shaderLocations = {3};
  auto pipeline = gpu->createRenderPipeline(pipelineDescriptor);
  ASSERT_NE(pipeline, nullptr);

  const float vertices[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
  auto vertexBuffer = gpu->createBuffer(sizeof(vertices), GPUBufferUsage::VERTEX);
  ASSERT_NE(vertexBuffer, nullptr);
  auto* mapped = static_cast<float*>(vertexBuffer->map());
  ASSERT_NE(mapped, nullptr);
  std::memcpy(mapped, vertices, sizeof(vertices));
  vertexBuffer->unmap();

  TextureDescriptor targetDescriptor(
      4, 4, PixelFormat::RGBA_8888, false, 1,
      TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING);
  auto target = gpu->createTexture(targetDescriptor);
  ASSERT_NE(target, nullptr);
  auto encoder = gpu->createCommandEncoder();
  ASSERT_NE(encoder, nullptr);
  RenderPassDescriptor passDescriptor(target, LoadAction::Clear, StoreAction::Store,
                                      PMColor::Transparent());
  auto renderPass = encoder->beginRenderPass(passDescriptor);
  ASSERT_NE(renderPass, nullptr);
  renderPass->setPipeline(pipeline);
  renderPass->setVertexBuffer(0, vertexBuffer);
  renderPass->draw(PrimitiveType::TriangleStrip, 4);
  renderPass->end();
  auto commandBuffer = encoder->finish();
  ASSERT_NE(commandBuffer, nullptr);
  gpu->queue()->submit(commandBuffer);
  gpu->queue()->waitUntilCompleted();

  auto surface = Surface::MakeFrom(context, target->getBackendTexture(), ImageOrigin::TopLeft);
  ASSERT_NE(surface, nullptr);
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  uint32_t pixel = 0;
  ASSERT_TRUE(surface->readPixels(info, &pixel, 2, 2));
  EXPECT_EQ(pixel, 0xFF00FF00u) << "the CPU attribute name differs from the shader input, so only "
                                   "the declared slot can bind it";
}

TGFX_TEST(GLRenderTest, ExplicitAttributeLocationUsesTheDeclaredSlot) {
  CheckExplicitAttributeLocation(false);
}

TGFX_TEST(GLRenderTest, AttributeMetadataBindsAnAliasedInput) {
  CheckExplicitAttributeLocation(true);
}

static void CheckAttributeMap(const char* source, const std::map<unsigned, std::string>& names,
                              bool valid) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  ShaderModuleDescriptor vs = {};
  vs.code = WithContextPrologue(context, source);
  vs.glAttributeNames = names;
  ShaderModuleDescriptor fs = {};
  fs.stage = ShaderStage::Fragment;
  fs.code = WithContextPrologue(context, "out vec4 color; void main() { color = vec4(1.0); }");
  RenderPipelineDescriptor desc = {};
  desc.vertex.module = gpu->createShaderModule(vs);
  desc.fragment.module = gpu->createShaderModule(fs);
  ASSERT_TRUE(desc.vertex.module && desc.fragment.module);
  VertexBufferLayout layout({{"cpu0", VertexFormat::Float2}, {"cpu1", VertexFormat::Float2}});
  layout.shaderLocations = {3, 4};
  desc.vertex.bufferLayouts = {layout};
  desc.fragment.colorAttachments.push_back({});
  EXPECT_EQ(gpu->createRenderPipeline(desc) != nullptr, valid);
}

TGFX_TEST(GLRenderTest, RejectsInvalidAttributeMetadata) {
  const char* source = "in vec2 a; in vec2 b; void main() { gl_Position = vec4(a, b); }";
  CheckAttributeMap(source, {{3, "a"}, {4, "b"}}, true);
  CheckAttributeMap(source, {{2, "a"}, {4, "b"}}, false);
  CheckAttributeMap(source, {{999, "a"}, {4, "b"}}, false);
  CheckAttributeMap(source, {{3, "a"}, {4, "a"}}, false);
  CheckAttributeMap(source, {{3, "a"}}, false);
  CheckAttributeMap(source, {{3, "a"}, {4, "wrong"}}, false);
}

TGFX_TEST(GLRenderTest, MatrixAttributeUsesOneBaseName) {
  const char* source = "in mat2 basis; void main() { gl_Position = vec4(basis[0], basis[1]); }";
  CheckAttributeMap(source, {{3, "basis"}}, true);
  CheckAttributeMap(source, {{4, "basis"}}, false);
}

TGFX_TEST(GLRenderTest, RejectsAnAttributeLocationCountMismatch) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto gpu = context->gpu();
  ASSERT_NE(gpu, nullptr);

  ShaderModuleDescriptor vertexDescriptor = {};
  vertexDescriptor.stage = ShaderStage::Vertex;
  vertexDescriptor.code =
      WithContextPrologue(context,
                          "in vec2 position;\n"
                          "void main() { gl_Position = vec4(position, 0.0, 1.0); }\n");
  auto vertexModule = gpu->createShaderModule(vertexDescriptor);
  ASSERT_NE(vertexModule, nullptr);
  ShaderModuleDescriptor fragmentDescriptor = {};
  fragmentDescriptor.stage = ShaderStage::Fragment;
  fragmentDescriptor.code = WithContextPrologue(context,
                                                "out vec4 fragmentColor;\n"
                                                "void main() { fragmentColor = vec4(1.0); }\n");
  auto fragmentModule = gpu->createShaderModule(fragmentDescriptor);
  ASSERT_NE(fragmentModule, nullptr);

  RenderPipelineDescriptor pipelineDescriptor = {};
  VertexBufferLayout vertexLayout({{"position", VertexFormat::Float2}});
  vertexLayout.shaderLocations = {0, 1};
  pipelineDescriptor.vertex.bufferLayouts = {vertexLayout};
  pipelineDescriptor.vertex.module = vertexModule;
  pipelineDescriptor.fragment.module = fragmentModule;
  pipelineDescriptor.fragment.colorAttachments.push_back({});
  EXPECT_EQ(gpu->createRenderPipeline(pipelineDescriptor), nullptr);
}

TGFX_TEST(GLRenderTest, TileModeFallback) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto codec = MakeImageCodec("resources/apitest/rotation.jpg");
  ASSERT_TRUE(codec != nullptr);
  Bitmap bitmap(codec->width(), codec->height(), false, false, codec->colorSpace());
  ASSERT_FALSE(bitmap.isEmpty());
  auto pixels = bitmap.lockPixels();
  ASSERT_TRUE(pixels != nullptr);
  auto result = codec->readPixels(bitmap.info(), pixels);
  ASSERT_TRUE(result);
  auto gpu = static_cast<GLGPU*>(context->gpu());
  auto gl = gpu->functions();
  GLTextureInfo glInfo = CreateRectangleTexture(context, bitmap.width(), bitmap.height());
  ASSERT_TRUE(glInfo.id != 0);
  const auto& textureFormat =
      gpu->caps()->getTextureFormat(ColorTypeToPixelFormat(bitmap.colorType()));
  gl->texImage2D(glInfo.target, 0, static_cast<int>(textureFormat.internalFormatTexImage),
                 bitmap.width(), bitmap.height(), 0, textureFormat.externalFormat,
                 textureFormat.externalType, pixels);
  bitmap.unlockPixels();
  BackendTexture backendTexture(glInfo, bitmap.width(), bitmap.height());
  auto image = Image::MakeFrom(context, backendTexture, ImageOrigin::TopLeft, bitmap.colorSpace());
  ASSERT_TRUE(image != nullptr);
  image = image->makeOriented(codec->orientation());
  ASSERT_TRUE(image != nullptr);
  auto surface = Surface::Make(context, image->width() / 2, image->height() / 2);
  auto canvas = surface->getCanvas();
  Paint paint;
  SamplingOptions sampling(FilterMode::Linear, MipmapMode::Nearest);
  auto shader = Shader::MakeImageShader(image, TileMode::Repeat, TileMode::Mirror, sampling)
                    ->makeWithMatrix(Matrix::MakeScale(0.125f));
  paint.setShader(shader);
  canvas->translate(100, 100);
  auto drawRect = Rect::MakeXYWH(0, 0, surface->width() - 200, surface->height() - 200);
  canvas->drawRect(drawRect, paint);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/TileModeFallback"));
  gl->deleteTextures(1, &glInfo.id);
}

TGFX_TEST(GLRenderTest, rectangleTextureAsBlendDst) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto glInfo = CreateRectangleTexture(context, 110, 110);
  ASSERT_TRUE(glInfo.id > 0);
  auto backendTexture = BackendTexture(glInfo, 110, 110);
  auto surface = Surface::MakeFrom(context, backendTexture, ImageOrigin::TopLeft, 4);
  auto canvas = surface->getCanvas();
  canvas->clear();
  auto image = MakeImage("resources/apitest/imageReplacement.png");
  ASSERT_TRUE(image != nullptr);
  canvas->drawImage(image);
  image = MakeImage("resources/apitest/image_as_mask.png");
  ASSERT_TRUE(image != nullptr);
  Paint paint = {};
  paint.setBlendMode(BlendMode::Multiply);
  canvas->drawImage(image, &paint);
  EXPECT_TRUE(Baseline::Compare(surface, "ImageRenderTest/hardware_render_target_blend"));
  auto gl = static_cast<GLGPU*>(context->gpu())->functions();
  gl->deleteTextures(1, &(glInfo.id));
}

static constexpr int GlyphSurfaceWidth = 160;
static constexpr int GlyphSurfaceHeight = 100;

static std::shared_ptr<Surface> DrawColorGlyph(Context* context,
                                               const std::shared_ptr<Typeface>& typeface,
                                               const std::string& text) {
  auto surface = Surface::Make(context, GlyphSurfaceWidth, GlyphSurfaceHeight);
  if (surface == nullptr) {
    return nullptr;
  }
  auto canvas = surface->getCanvas();
  canvas->clear();
  Font font(typeface, 64);
  Paint paint;
  canvas->drawSimpleText(text, 20, 80, font, paint);
  return surface;
}

static std::vector<uint8_t> ReadGlyphSurface(Surface* surface) {
  std::vector<uint8_t> pixels(static_cast<size_t>(GlyphSurfaceWidth * GlyphSurfaceHeight * 4));
  auto info = ImageInfo::Make(GlyphSurfaceWidth, GlyphSurfaceHeight, ColorType::RGBA_8888,
                              AlphaType::Premultiplied);
  if (surface == nullptr || !surface->readPixels(info, pixels.data())) {
    return {};
  }
  return pixels;
}

// Draws two color glyphs on a fresh device, adding them to the atlas in the same order either
// within one flush or across two flushes, and returns the pixels of the second glyph.
static std::vector<uint8_t> RenderSecondColorGlyph(const std::shared_ptr<Typeface>& typeface,
                                                   bool flushBetween) {
  auto device = GLDevice::Make();
  if (device == nullptr) {
    return {};
  }
  auto context = device->lockContext();
  if (context == nullptr) {
    return {};
  }
  auto first = DrawColorGlyph(context, typeface, "\xF0\x9F\x98\x80");
  if (flushBetween) {
    ReadGlyphSurface(first.get());
  }
  auto second = DrawColorGlyph(context, typeface, "\xF0\x9F\x8E\x89");
  auto pixels = ReadGlyphSurface(second.get());
  device->unlock();
  return pixels;
}

// A color glyph added to an atlas page that an earlier flush already uploaded must still reach the
// GPU. On desktop GL an IOSurface-backed page is copied into a 2D texture at import, so writing
// later glyphs into the locked IOSurface never reached the texture and the glyph rendered blank.
// Both runs add the same glyphs in the same order, so the cells land at the same atlas offsets
// and the only difference is whether the second glyph arrives in a later flush; the results must
// be identical.
TGFX_TEST(GLRenderTest, ColorGlyphAtlasIncrementalUpload) {
  auto typeface =
      Typeface::MakeFromPath(ProjectPath::Absolute("resources/font/NotoColorEmoji.ttf"));
  ASSERT_TRUE(typeface != nullptr);
  auto reference = RenderSecondColorGlyph(typeface, false);
  ASSERT_FALSE(reference.empty());
  size_t coveredPixels = 0;
  for (size_t i = 3; i < reference.size(); i += 4) {
    coveredPixels += reference[i] != 0 ? 1 : 0;
  }
  ASSERT_GT(coveredPixels, 0u);
  auto incremental = RenderSecondColorGlyph(typeface, true);
  ASSERT_FALSE(incremental.empty());
  EXPECT_EQ(incremental, reference);
}

}  // namespace tgfx
