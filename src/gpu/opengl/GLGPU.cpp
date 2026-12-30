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

#include "GLGPU.h"
#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <unordered_set>
#include "gpu/ShaderDump.h"
#include "gpu/TextureBindingValidation.h"
#include "gpu/VertexLayoutValidation.h"
#include "gpu/opengl/GLBuffer.h"
#if defined(__EMSCRIPTEN__)
#include "gpu/opengl/webgl/WebGLBuffer.h"
#endif
#include "gpu/opengl/GLCommandEncoder.h"
#include "gpu/opengl/GLDepthStencilTexture.h"
#include "gpu/opengl/GLExternalTexture.h"
#include "gpu/opengl/GLMultisampleTexture.h"
#include "gpu/opengl/GLRenderPipeline.h"
#include "gpu/opengl/GLSampler.h"
#include "gpu/opengl/GLSemaphore.h"
#include "gpu/opengl/GLShaderModule.h"
#include "gpu/opengl/GLUtil.h"

namespace tgfx {
GLGPU::GLGPU(std::shared_ptr<GLInterface> glInterface)
    : _state(std::make_shared<GLState>(glInterface)), interface(std::move(glInterface)) {
  commandQueue = std::make_unique<GLCommandQueue>(this);
}

GLGPU::~GLGPU() {
  // The Device owner must call releaseAll() before deleting this GLGPU, otherwise, GPU resources
  // may leak.
  DEBUG_ASSERT(returnQueue == nullptr);
  DEBUG_ASSERT(resources.empty());
}

std::shared_ptr<GPUBuffer> GLGPU::createBuffer(size_t size, uint32_t usage) {
  if (isReleased()) {
    return nullptr;
  }
  if (size == 0) {
    return nullptr;
  }
  unsigned target = GLBuffer::GetTarget(usage);
  if (target == 0) {
    LOGE("GLGPU::createBuffer() invalid buffer usage!");
    return nullptr;
  }
  auto gl = interface->functions();
  unsigned bufferID = 0;
  gl->genBuffers(1, &bufferID);
  if (bufferID == 0) {
    return nullptr;
  }
  gl->bindBuffer(target, bufferID);
  unsigned glUsage = usage & GPUBufferUsage::READBACK ? GL_STREAM_READ : GL_STATIC_DRAW;
  gl->bufferData(target, static_cast<GLsizeiptr>(size), nullptr, glUsage);
#if defined(__EMSCRIPTEN__)
  return makeResource<WebGLBuffer>(interface, bufferID, size, usage);
#else
  return makeResource<GLBuffer>(interface, bufferID, size, usage);
#endif
}

std::shared_ptr<Texture> GLGPU::createTexture(const TextureDescriptor& descriptor) {
  if (isReleased()) {
    return nullptr;
  }
  if (descriptor.width <= 0 || descriptor.height <= 0 ||
      descriptor.format == PixelFormat::Unknown || descriptor.mipLevelCount < 1 ||
      descriptor.sampleCount < 1 || descriptor.usage == 0) {
    LOGE("GLGPU::createTexture() invalid texture descriptor!");
    return nullptr;
  }
  if (descriptor.sampleCount > 1) {
    return GLMultisampleTexture::MakeFrom(this, descriptor);
  }
  if (descriptor.format == PixelFormat::DEPTH24_STENCIL8) {
    return GLDepthStencilTexture::MakeFrom(this, descriptor);
  }
  if (descriptor.usage & TextureUsage::RENDER_ATTACHMENT &&
      !isFormatRenderable(descriptor.format)) {
    LOGE("GLGPU::createTexture() format is not renderable, but usage includes RENDER_ATTACHMENT!");
    return nullptr;
  }
  auto gl = functions();
  // Clear the previously generated GLError, causing the subsequent CheckGLError to return an
  // incorrect result.
  ClearGLError(gl);
  unsigned target = GL_TEXTURE_2D;
  unsigned textureID = 0;
  gl->genTextures(1, &textureID);
  if (textureID == 0) {
    return nullptr;
  }
  auto texture = makeResource<GLTexture>(descriptor, target, textureID);
  _state->bindTexture(texture.get());
  auto& textureFormat = interface->caps()->getTextureFormat(descriptor.format);
  bool success = true;
  // Texture memory must be allocated first on the web platform then can write pixels.
  for (int level = 0; level < descriptor.mipLevelCount && success; level++) {
    auto twoToTheMipLevel = 1 << level;
    auto currentWidth = std::max(1, descriptor.width / twoToTheMipLevel);
    auto currentHeight = std::max(1, descriptor.height / twoToTheMipLevel);
    gl->texImage2D(target, level, static_cast<int>(textureFormat.internalFormatTexImage),
                   currentWidth, currentHeight, 0, textureFormat.externalFormat,
                   textureFormat.externalType, nullptr);
    success = CheckGLError(gl);
  }
  if (!success) {
    return nullptr;
  }
  if (descriptor.usage & TextureUsage::RENDER_ATTACHMENT && !texture->checkFrameBuffer(this)) {
    return nullptr;
  }
  return texture;
}

std::shared_ptr<Texture> GLGPU::importBackendTexture(const BackendTexture& backendTexture,
                                                     uint32_t usage, bool adopted) {
  if (isReleased()) {
    return nullptr;
  }
  GLTextureInfo textureInfo = {};
  if (!backendTexture.getGLTextureInfo(&textureInfo)) {
    return nullptr;
  }
  auto format = backendTexture.format();
  if (usage & TextureUsage::RENDER_ATTACHMENT && !isFormatRenderable(format)) {
    LOGE(
        "GLGPU::importExternalTexture() format is not renderable but RENDER_ATTACHMENT usage is "
        "set!");
    return nullptr;
  }
  TextureDescriptor descriptor = {
      backendTexture.width(), backendTexture.height(), format, false, 1, usage};
  std::shared_ptr<GLTexture> texture = nullptr;
  if (adopted) {
    texture = makeResource<GLTexture>(descriptor, textureInfo.target, textureInfo.id);
  } else {
    texture = makeResource<GLExternalTexture>(descriptor, textureInfo.target, textureInfo.id);
  }
  if (usage & TextureUsage::RENDER_ATTACHMENT && !texture->checkFrameBuffer(this)) {
    return nullptr;
  }
  return texture;
}

std::shared_ptr<Texture> GLGPU::importBackendRenderTarget(const BackendRenderTarget& renderTarget) {
  if (isReleased()) {
    return nullptr;
  }
  GLFrameBufferInfo frameBufferInfo = {};
  if (!renderTarget.getGLFramebufferInfo(&frameBufferInfo)) {
    return nullptr;
  }
  auto format = renderTarget.format();
  if (!isFormatRenderable(format)) {
    return nullptr;
  }
  TextureDescriptor descriptor = {
      renderTarget.width(),           renderTarget.height(), format, false, 1,
      TextureUsage::RENDER_ATTACHMENT};
  return makeResource<GLExternalTexture>(descriptor, static_cast<unsigned>(GL_TEXTURE_2D), 0u,
                                         frameBufferInfo.id);
}

std::shared_ptr<Semaphore> GLGPU::importBackendSemaphore(const BackendSemaphore& semaphore) {
  if (isReleased()) {
    return nullptr;
  }
  auto gl = functions();
  GLSyncInfo glSyncInfo = {};
  if (gl->waitSync == nullptr || gl->deleteSync == nullptr || !semaphore.getGLSync(&glSyncInfo) ||
      glSyncInfo.sync == nullptr) {
    return nullptr;
  }
  return makeResource<GLSemaphore>(glSyncInfo.sync);
}

BackendSemaphore GLGPU::stealBackendSemaphore(std::shared_ptr<Semaphore> semaphore) {
  if (semaphore == nullptr || semaphore.use_count() > 1) {
    return {};
  }
  auto backendSemaphore = semaphore->getBackendSemaphore();
  static_cast<GLSemaphore*>(semaphore.get())->_glSync = nullptr;
  return backendSemaphore;
}

static int ToGLWrap(AddressMode wrapMode) {
  switch (wrapMode) {
    case AddressMode::ClampToEdge:
      return GL_CLAMP_TO_EDGE;
    case AddressMode::Repeat:
      return GL_REPEAT;
    case AddressMode::MirrorRepeat:
      return GL_MIRRORED_REPEAT;
    case AddressMode::ClampToBorder:
      return GL_CLAMP_TO_BORDER;
  }
  return GL_REPEAT;
}

std::shared_ptr<Sampler> GLGPU::createSampler(const SamplerDescriptor& descriptor) {
  if (isReleased()) {
    return nullptr;
  }
  int minFilter = GL_LINEAR;
  switch (descriptor.mipmapMode) {
    case MipmapMode::None:
      minFilter = descriptor.minFilter == FilterMode::Nearest ? GL_NEAREST : GL_LINEAR;
      break;
    case MipmapMode::Nearest:
      minFilter = descriptor.minFilter == FilterMode::Nearest ? GL_NEAREST_MIPMAP_NEAREST
                                                              : GL_LINEAR_MIPMAP_NEAREST;
      break;
    case MipmapMode::Linear:
      minFilter = descriptor.minFilter == FilterMode::Nearest ? GL_NEAREST_MIPMAP_LINEAR
                                                              : GL_LINEAR_MIPMAP_LINEAR;
      break;
  }
  int magFilter = descriptor.magFilter == FilterMode::Nearest ? GL_NEAREST : GL_LINEAR;
  return std::make_shared<GLSampler>(ToGLWrap(descriptor.addressModeX),
                                     ToGLWrap(descriptor.addressModeY), minFilter, magFilter);
}

#if !defined(NO_LOG) && (defined(DEBUG) || !defined(TGFX_BUILD_FOR_WEB))
static void LogShaderFailure(const GLFunctions* gl, unsigned shader, ShaderStage stage,
                             const std::string& source) {
  int length = 0;
  gl->getShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
#ifndef DEBUG
  length = std::min(length, 4096);
#endif
  std::vector<char> log(static_cast<size_t>(std::max(1, length)));
  gl->getShaderInfoLog(shader, static_cast<int>(log.size()), nullptr, log.data());
  LOGE("Could not compile %s shader: %s", stage == ShaderStage::Vertex ? "vertex" : "fragment",
       log.data());
  size_t firstLine = 1;
  size_t lastLine = source.size() + 1;
  size_t budget = source.size();
#ifndef DEBUG
  // Drivers commonly report 0:line or 0(line). Keep a short excerpt around the first error.
  const std::string_view message(log.data());
  const auto marker = std::min(message.find("0:"), message.find("0("));
  if (marker != std::string_view::npos) {
    const auto line = std::strtoul(log.data() + marker + 2, nullptr, 10);
    if (line > 2 && line <= source.size()) {
      firstLine = line - 2;
    }
  }
  lastLine = firstLine + 4;
  budget = 2048;
#endif
  size_t start = 0;
  for (size_t line = 1; line <= lastLine && start < source.size() && budget > 0; ++line) {
    const auto end = source.find('\n', start);
    if (line >= firstLine) {
      const auto count = std::min(budget, std::min(end, source.size()) - start);
      LOGE("%zu | %.*s", line, static_cast<int>(count), source.data() + start);
      budget -= count;
    }
    if (end == std::string::npos) {
      break;
    }
    start = end + 1;
  }
}
#endif

std::shared_ptr<ShaderModule> GLGPU::createShaderModule(const ShaderModuleDescriptor& descriptor) {
  if (isReleased()) {
    return nullptr;
  }
  DumpShaderModule(descriptor);
  if (descriptor.format != ShaderCodeFormat::GLSL) {
    LOGE(
        "GLGPU::createShaderModule() unsupported shader format; the OpenGL backend only accepts "
        "GLSL source text.");
    return nullptr;
  }
  if (descriptor.code.empty()) {
    LOGE("GLGPU::createShaderModule() shader code is empty!");
    return nullptr;
  }
  unsigned shaderType = 0;
  switch (descriptor.stage) {
    case ShaderStage::Vertex:
      shaderType = GL_VERTEX_SHADER;
      break;
    case ShaderStage::Fragment:
      shaderType = GL_FRAGMENT_SHADER;
      break;
  }
  auto gl = interface->functions();
  auto shader = gl->createShader(shaderType);
  auto& code = descriptor.code;
  const char* files[] = {code.c_str()};
  gl->shaderSource(shader, 1, files, nullptr);
  gl->compileShader(shader);
#if defined(DEBUG) || !defined(TGFX_BUILD_FOR_WEB)
  int success;
  gl->getShaderiv(shader, GL_COMPILE_STATUS, &success);
  if (!success) {
#ifndef NO_LOG
    LogShaderFailure(gl, shader, descriptor.stage, code);
#endif
    gl->deleteShader(shader);
    return nullptr;
  }
#endif
  return makeResource<GLShaderModule>(shader, descriptor.glAttributeNames);
}

namespace {
using AttributeNames = std::map<unsigned, std::string>;

bool HasAttributeSlot(const VertexDescriptor& vertex, unsigned slot) {
  unsigned ordinal = 0;
  for (const auto& layout : vertex.bufferLayouts) {
    for (size_t i = 0; i < layout.attributes.size(); ++i, ++ordinal) {
      if ((layout.shaderLocations.empty() ? ordinal : layout.shaderLocations[i]) == slot) {
        return true;
      }
    }
  }
  return false;
}

bool ValidateAttributeNames(const VertexDescriptor& vertex, const AttributeNames& names,
                            unsigned limit) {
  std::unordered_set<std::string_view> used;
  for (const auto& [slot, name] : names) {
    if ((limit && slot >= limit) || !HasAttributeSlot(vertex, slot) || name.empty() ||
        name.find('\0') != std::string::npos || name.compare(0, 3, "gl_") == 0 ||
        !used.insert(name).second) {
      LOGE("Invalid GL attribute '%s' at location %u.", name.c_str(), slot);
      return false;
    }
  }
  return true;
}

int AttributeColumns(unsigned type) {
  switch (type) {
    case GL_FLOAT_MAT2:
    case GL_FLOAT_MAT2x3:
    case GL_FLOAT_MAT2x4:
      return 2;
    case GL_FLOAT_MAT3:
    case GL_FLOAT_MAT3x2:
    case GL_FLOAT_MAT3x4:
      return 3;
    case GL_FLOAT_MAT4:
    case GL_FLOAT_MAT4x2:
    case GL_FLOAT_MAT4x3:
      return 4;
    default:
      return 1;
  }
}

// Only the linker knows which inputs survived optimization. Check their base names and all
// occupied slots without requiring metadata for every matrix column or unused layout attribute.
bool ValidateLinkedAttributes(const GLFunctions* gl, unsigned program,
                              const VertexDescriptor& vertex, const AttributeNames& names) {
  if (!gl->getActiveAttrib) return false;
  int count = 0;
  int capacity = 0;
  gl->getProgramiv(program, GL_ACTIVE_ATTRIBUTES, &count);
  gl->getProgramiv(program, GL_ACTIVE_ATTRIBUTE_MAX_LENGTH, &capacity);
  if (count > 0 && capacity <= 0) return false;
  std::vector<char> storage(static_cast<size_t>(capacity));
  for (int i = 0; i < count; ++i) {
    int size = 0;
    unsigned type = 0;
    gl->getActiveAttrib(program, static_cast<unsigned>(i), capacity, nullptr, &size, &type,
                        storage.data());
    std::string name(storage.data());
    if (name.compare(0, 3, "gl_") == 0) continue;
    if (name.size() >= 3 && name.compare(name.size() - 3, 3, "[0]") == 0)
      name.resize(name.size() - 3);
    auto location = gl->getAttribLocation(program, name.c_str());
    if (location < 0 || !HasAttributeSlot(vertex, static_cast<unsigned>(location))) {
      LOGE("No vertex layout slot for GL attribute '%s' at location %d.", name.c_str(), location);
      return false;
    }
    // A shader with explicit locations can use different names from the CPU layout.
    auto entry = names.find(static_cast<unsigned>(location));
    if (!names.empty() && (entry == names.end() || entry->second != name)) {
      LOGE("GL attribute '%s' linked at unexpected location %d.", name.c_str(), location);
      return false;
    }
    for (int offset = 1; offset < size * AttributeColumns(type); ++offset) {
      auto slot = static_cast<unsigned>(location + offset);
      if (!HasAttributeSlot(vertex, slot) || names.count(slot)) {
        LOGE("Invalid continuation slot %u for GL attribute '%s'.", slot, name.c_str());
        return false;
      }
    }
  }
  return CheckGLError(gl);
}
}  // namespace

std::shared_ptr<RenderPipeline> GLGPU::createRenderPipeline(
    const RenderPipelineDescriptor& descriptor) {
  if (isReleased()) {
    return nullptr;
  }
  if (!ValidateTextureBindings(descriptor.layout, *limits()) ||
      !ValidateVertexLayouts(descriptor.vertex, limits()->maxVertexAttributes, true)) {
    return nullptr;
  }
  auto vertexModule = static_cast<GLShaderModule*>(descriptor.vertex.module.get());
  auto fragmentModule = static_cast<GLShaderModule*>(descriptor.fragment.module.get());
  if (vertexModule == nullptr || vertexModule->shader() == 0 || fragmentModule == nullptr ||
      fragmentModule->shader() == 0) {
    LOGE("GLGPU::createRenderPipeline() invalid shader module!");
    return nullptr;
  }
  auto gl = interface->functions();
  bool explicitLocations = false;
  for (const auto& layout : descriptor.vertex.bufferLayouts) {
    explicitLocations = explicitLocations || !layout.shaderLocations.empty();
  }
  if (descriptor.vertex.bufferLayouts.empty()) {
    LOGE("GLGPU::createRenderPipeline() invalid vertex attributes, no buffer layouts set!");
    return nullptr;
  }
  if (descriptor.vertex.bufferLayouts[0].stride == 0) {
    LOGE("GLGPU::createRenderPipeline() invalid vertex attributes, vertex stride is 0!");
    return nullptr;
  }
  if (descriptor.fragment.colorAttachments.empty()) {
    LOGE("GLGPU::createRenderPipeline() invalid color attachments, no color attachments!");
    return nullptr;
  }
  if (descriptor.fragment.colorAttachments.size() > 1) {
    LOGE(
        "GLGPU::createRenderPipeline() Multiple color attachments are not yet supported in "
        "OpenGL!");
    return nullptr;
  }
  const auto& names = vertexModule->attributeNames();
  if (explicitLocations && !names.empty() &&
      !ValidateAttributeNames(descriptor.vertex, names, limits()->maxVertexAttributes)) {
    return nullptr;
  }
  if (explicitLocations) ClearGLError(gl);
  auto programID = gl->createProgram();
  gl->attachShader(programID, vertexModule->shader());
  gl->attachShader(programID, fragmentModule->shader());
  if (explicitLocations) {
    if (gl->bindAttribLocation == nullptr) {
      LOGE("GLGPU::createRenderPipeline() cannot bind explicit attribute locations");
      gl->deleteProgram(programID);
      return nullptr;
    }
    if (!vertexModule->attributeNames().empty()) {
      for (const auto& [location, name] : vertexModule->attributeNames()) {
        gl->bindAttribLocation(programID, location, name.c_str());
      }
    } else {
      uint32_t flattenedLocation = 0;
      for (const auto& layout : descriptor.vertex.bufferLayouts) {
        for (size_t index = 0; index < layout.attributes.size(); ++index) {
          const auto location =
              layout.shaderLocations.empty() ? flattenedLocation : layout.shaderLocations[index];
          gl->bindAttribLocation(programID, location, layout.attributes[index].name().c_str());
          ++flattenedLocation;
        }
      }
    }
    if (!CheckGLError(gl)) {
      gl->deleteProgram(programID);
      return nullptr;
    }
  }
  gl->linkProgram(programID);
  int success = 0;
  gl->getProgramiv(programID, GL_LINK_STATUS, &success);
  if (!success) {
    char infoLog[512] = {};
    gl->getProgramInfoLog(programID, sizeof(infoLog), nullptr, infoLog);
    gl->deleteProgram(programID);
    LOGE("GLGPU::createRenderPipeline() Could not link program: %s", infoLog);
    return nullptr;
  }
  if (explicitLocations &&
      !ValidateLinkedAttributes(gl, programID, descriptor.vertex, names)) {
    gl->deleteProgram(programID);
    return nullptr;
  }
  auto pipeline = makeResource<GLRenderPipeline>(programID);
  if (!pipeline->setPipelineDescriptor(this, descriptor)) {
    return nullptr;
  }
  return pipeline;
}

std::shared_ptr<CommandEncoder> GLGPU::createCommandEncoder() {
  if (isReleased()) {
    return nullptr;
  }
  processUnreferencedResources();
  return std::make_shared<GLCommandEncoder>(this);
}

void GLGPU::processUnreferencedResources() {
  if (isReleased()) {
    return;
  }
  while (auto resource = static_cast<GLResource*>(returnQueue->dequeue())) {
    resources.erase(resource->cachedPosition);
    resource->onRelease(this);
    delete resource;
  }
}

void GLGPU::releaseAll(bool releaseGPU) {
  if (isReleased()) {
    return;
  }
  _state->releaseSamplers(releaseGPU);
  if (releaseGPU) {
    for (auto& resource : resources) {
      resource->onRelease(this);
    }
  }
  resources.clear();
  returnQueue = nullptr;
}

std::shared_ptr<GLResource> GLGPU::addResource(GLResource* resource) {
  DEBUG_ASSERT(resource != nullptr);
  resources.push_back(resource);
  resource->cachedPosition = --resources.end();
  return std::static_pointer_cast<GLResource>(returnQueue->makeShared(resource));
}

}  // namespace tgfx
