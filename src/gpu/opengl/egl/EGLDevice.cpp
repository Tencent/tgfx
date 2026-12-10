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

#include "tgfx/gpu/opengl/egl/EGLDevice.h"
#include <cstring>
#include "core/utils/Log.h"
#include "gpu/DeviceRegistry.h"
#include "gpu/opengl/GLDefines.h"
#include "gpu/opengl/GLFunctions.h"
#include "gpu/opengl/GLGPU.h"
#include "gpu/opengl/egl/EGLGPU.h"
#include "tgfx/gpu/opengl/egl/EGLGlobals.h"

#ifndef EGL_GL_COLORSPACE_DISPLAY_P3_PASSTHROUGH_EXT
#define EGL_GL_COLORSPACE_DISPLAY_P3_PASSTHROUGH_EXT -1
#endif

#ifndef EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT
#define EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT 0x3138
#endif

#ifndef EGL_LOSE_CONTEXT_ON_RESET_EXT
#define EGL_LOSE_CONTEXT_ON_RESET_EXT 0x31BF
#endif

namespace tgfx {
// The surface a window of a shared device wants current for the lock this thread is acquiring. It
// is per thread rather than per device because the thread may have to wait for the device while
// another thread holds it, and that thread's unlock must not reset what this thread asked for.
static thread_local EGLSurface PendingWindowSurface = EGL_NO_SURFACE;

static std::vector<EGLint> GetValidAttributes(const std::vector<EGLint>& attributes) {
  if (!attributes.empty() && attributes.back() == EGL_NONE) {
    return attributes;
  }
  auto tempAttributes = attributes;
  tempAttributes.push_back(EGL_NONE);
  return tempAttributes;
}

static EGLContext CreateContext(EGLContext sharedContext, EGLDisplay eglDisplay,
                                EGLConfig eglConfig, bool contextRobustnessSupported) {
  // Try ES 3 with robustness if supported.
  if (contextRobustnessSupported) {
    static const EGLint robust3Attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3,
                                               EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT,
                                               EGL_LOSE_CONTEXT_ON_RESET_EXT, EGL_NONE};
    auto eglContext = eglCreateContext(eglDisplay, eglConfig, sharedContext, robust3Attributes);
    if (eglContext != EGL_NO_CONTEXT) {
      return eglContext;
    }
    // Try ES 2 with robustness.
    static const EGLint robust2Attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 2,
                                               EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT,
                                               EGL_LOSE_CONTEXT_ON_RESET_EXT, EGL_NONE};
    eglContext = eglCreateContext(eglDisplay, eglConfig, sharedContext, robust2Attributes);
    if (eglContext != EGL_NO_CONTEXT) {
      return eglContext;
    }
    // Robustness creation failed, fall through to non-robust path.
  }
  static const EGLint context3Attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  auto eglContext = eglCreateContext(eglDisplay, eglConfig, sharedContext, context3Attributes);
  if (eglContext != EGL_NO_CONTEXT) {
    return eglContext;
  }
  LOGE("EGLDevice CreateContext() version 3: error=%d", eglGetError());
  static const EGLint context2Attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
  eglContext = eglCreateContext(eglDisplay, eglConfig, sharedContext, context2Attributes);
  if (eglContext == EGL_NO_CONTEXT) {
    LOGE("EGLDevice CreateContext() version 2: error=%d", eglGetError());
  }
  return eglContext;
}

#if defined(TGFX_USE_ANGLE)
// Create a fixed-size window surface for ANGLE, as ANGLE can only detect resizes during a swap.
// https://groups.google.com/g/angleproject/c/j3SF7nVIpD8
static EGLSurface CreateFixedSizeSurfaceForAngle(EGLNativeWindowType nativeWindow,
                                                 EGLConfig eglConfig,
                                                 const EGLGlobals* eglGlobals) {
  if (nativeWindow == nullptr) {
    return nullptr;
  }
  RECT rect;
  GetClientRect(nativeWindow, &rect);
  auto width = static_cast<int>(rect.right - rect.left);
  auto height = static_cast<int>(rect.bottom - rect.top);
  std::vector<EGLint> attributes = {EGL_FIXED_SIZE_ANGLE, EGL_TRUE, EGL_WIDTH, width,
                                    EGL_HEIGHT,           height};
  attributes.insert(attributes.end(), eglGlobals->windowSurfaceAttributes.begin(),
                    eglGlobals->windowSurfaceAttributes.end());
  attributes = GetValidAttributes(attributes);
  return eglCreateWindowSurface(eglGlobals->display, eglConfig, nativeWindow, attributes.data());
}
#endif

// Returns whether the platform can present the color space without loss.
static bool IsWindowColorSpaceSupported(const std::shared_ptr<ColorSpace>& colorSpace) {
  if (colorSpace == nullptr || ColorSpace::Equals(colorSpace.get(), ColorSpace::SRGB().get())) {
    return true;
  }
#if defined(TGFX_USE_ANGLE)
  return false;
#else
  if (!ColorSpace::Equals(colorSpace.get(), ColorSpace::DisplayP3().get())) {
    return false;
  }
  auto eglGlobals = EGLGlobals::Get();
  const char* extensions = eglQueryString(eglGlobals->display, EGL_EXTENSIONS);
  return extensions != nullptr &&
         strstr(extensions, "EGL_EXT_gl_colorspace_display_p3_passthrough") != nullptr;
#endif
}

static EGLSurface MakeWindowSurface(EGLNativeWindowType nativeWindow, EGLConfig eglConfig,
                                    const std::shared_ptr<ColorSpace>& colorSpace) {
  auto eglGlobals = EGLGlobals::Get();
#if defined(TGFX_USE_ANGLE)
  (void)colorSpace;
  return CreateFixedSizeSurfaceForAngle(nativeWindow, eglConfig, eglGlobals);
#else
  std::vector<EGLint> attributes = {};
  if (ColorSpace::Equals(colorSpace.get(), ColorSpace::DisplayP3().get())) {
    const char* extensions = eglQueryString(eglGlobals->display, EGL_EXTENSIONS);
    if (extensions && strstr(extensions, "EGL_EXT_gl_colorspace_display_p3_passthrough")) {
      attributes = {EGL_GL_COLORSPACE_KHR, EGL_GL_COLORSPACE_DISPLAY_P3_PASSTHROUGH_EXT};
    }
  }
  attributes.insert(attributes.end(), eglGlobals->windowSurfaceAttributes.begin(),
                    eglGlobals->windowSurfaceAttributes.end());
  attributes = GetValidAttributes(attributes);
  return eglCreateWindowSurface(eglGlobals->display, eglConfig, nativeWindow, attributes.data());
#endif
}

void* GLDevice::CurrentNativeHandle() {
  return eglGetCurrentContext();
}

std::shared_ptr<GLDevice> GLDevice::Current() {
  auto eglContext = eglGetCurrentContext();
  auto eglDisplay = eglGetCurrentDisplay();
  auto eglSurface = eglGetCurrentSurface(EGL_DRAW);
  return EGLDevice::Wrap(eglDisplay, eglSurface, eglContext, nullptr, true);
}

std::shared_ptr<GLDevice> GLDevice::Make(void* sharedContext) {
  auto eglGlobals = EGLGlobals::Get();
  std::vector<EGLint> attributes = GetValidAttributes(eglGlobals->pbufferSurfaceAttributes);
  auto eglSurface =
      eglCreatePbufferSurface(eglGlobals->display, eglGlobals->pbufferConfig, attributes.data());
  if (eglSurface == nullptr) {
    LOGE("GLDevice::Make() eglCreatePbufferSurface error=%d", eglGetError());
    return nullptr;
  }
  auto eglShareContext = reinterpret_cast<EGLContext>(sharedContext);
  auto eglContext = CreateContext(eglShareContext, eglGlobals->display, eglGlobals->pbufferConfig,
                                  eglGlobals->contextRobustnessSupported);
  if (eglContext == nullptr) {
    eglDestroySurface(eglGlobals->display, eglSurface);
    return nullptr;
  }
  auto device =
      EGLDevice::Wrap(eglGlobals->display, eglSurface, eglContext, eglShareContext, false);
  if (device == nullptr) {
    eglDestroyContext(eglGlobals->display, eglContext);
    eglDestroySurface(eglGlobals->display, eglSurface);
  }
  return device;
}

std::shared_ptr<EGLDevice> EGLDevice::MakeShared(std::shared_ptr<ColorSpace> colorSpace) {
  auto eglGlobals = EGLGlobals::Get();
  if (eglGlobals->display == nullptr || eglGlobals->windowConfig == nullptr) {
    LOGE("EGLDevice::MakeShared() EGL is not initialized.");
    return nullptr;
  }
  // The config is later handed to windows created from this device, so it must support window
  // surfaces. A 1x1 pbuffer is the idle surface when the display has no surfaceless context
  // support, and a surface can only be made current with a context created from its own config.
  auto eglConfig = eglGlobals->windowConfig;
  if (!eglGlobals->surfacelessContextSupported) {
    EGLint surfaceType = 0;
    eglGetConfigAttrib(eglGlobals->display, eglConfig, EGL_SURFACE_TYPE, &surfaceType);
    if ((surfaceType & EGL_PBUFFER_BIT) == 0) {
      LOGE("EGLDevice::MakeShared() The window EGLConfig does not support pbuffer surfaces.");
      return nullptr;
    }
  }
  EGLSurface eglSurface = EGL_NO_SURFACE;
  if (!eglGlobals->surfacelessContextSupported) {
    auto attributes = GetValidAttributes(eglGlobals->pbufferSurfaceAttributes);
    eglSurface = eglCreatePbufferSurface(eglGlobals->display, eglConfig, attributes.data());
    if (eglSurface == EGL_NO_SURFACE) {
      LOGE("EGLDevice::MakeShared() eglCreatePbufferSurface error=%d", eglGetError());
      return nullptr;
    }
  }
  auto eglContext = CreateContext(EGL_NO_CONTEXT, eglGlobals->display, eglConfig,
                                  eglGlobals->contextRobustnessSupported);
  if (eglContext == EGL_NO_CONTEXT) {
    if (eglSurface != EGL_NO_SURFACE) {
      eglDestroySurface(eglGlobals->display, eglSurface);
    }
    return nullptr;
  }
  auto device = EGLDevice::Wrap(eglGlobals->display, eglSurface, eglContext, EGL_NO_CONTEXT, false,
                                std::move(colorSpace));
  if (device == nullptr) {
    eglDestroyContext(eglGlobals->display, eglContext);
    if (eglSurface != EGL_NO_SURFACE) {
      eglDestroySurface(eglGlobals->display, eglSurface);
    }
    return nullptr;
  }
  device->eglConfig = eglConfig;
  return device;
}

std::shared_ptr<EGLDevice> EGLDevice::MakeFrom(EGLDisplay eglDisplay, EGLSurface eglSurface,
                                               EGLContext eglContext, bool adopted,
                                               std::shared_ptr<ColorSpace> colorSpace) {
  return EGLDevice::Wrap(eglDisplay, eglSurface, eglContext, nullptr, !adopted,
                         std::move(colorSpace));
}

std::shared_ptr<EGLDevice> EGLDevice::MakeFrom(EGLNativeWindowType nativeWindow,
                                               EGLContext sharedContext,
                                               std::shared_ptr<ColorSpace> colorSpace) {
  auto eglGlobals = EGLGlobals::Get();
  auto eglSurface = CreateWindowSurface(nativeWindow, eglGlobals->windowConfig, colorSpace);
  if (eglSurface == nullptr) {
    LOGE("EGLDevice::MakeFrom() eglCreateWindowSurface error=%d", eglGetError());
    return nullptr;
  }
  auto eglContext = CreateContext(sharedContext, eglGlobals->display, eglGlobals->windowConfig,
                                  eglGlobals->contextRobustnessSupported);
  if (eglContext == EGL_NO_CONTEXT) {
    eglDestroySurface(eglGlobals->display, eglSurface);
    return nullptr;
  }
  auto device = EGLDevice::Wrap(eglGlobals->display, eglSurface, eglContext, sharedContext, false,
                                std::move(colorSpace));
  if (device == nullptr) {
    eglDestroyContext(eglGlobals->display, eglContext);
    eglDestroySurface(eglGlobals->display, eglSurface);
  }
  return device;
}

std::shared_ptr<EGLDevice> EGLDevice::Wrap(EGLDisplay eglDisplay, EGLSurface eglSurface,
                                           EGLContext eglContext, EGLContext shareContext,
                                           bool externallyOwned,
                                           std::shared_ptr<ColorSpace> colorSpace) {
  auto glContext = GLDevice::Get(eglContext);
  if (glContext) {
    return std::static_pointer_cast<EGLDevice>(glContext);
  }
  if (eglDisplay == nullptr || eglContext == nullptr) {
    // eglSurface could be nullptr when there is 'EGL_KHR_surfaceless_context' support.
    return nullptr;
  }
  EGLContext oldEglContext = eglGetCurrentContext();
  EGLDisplay oldEglDisplay = eglGetCurrentDisplay();
  EGLSurface oldEglReadSurface = eglGetCurrentSurface(EGL_READ);
  EGLSurface oldEglDrawSurface = eglGetCurrentSurface(EGL_DRAW);
  if (oldEglContext != eglContext) {
    auto result = eglMakeCurrent(eglDisplay, eglSurface, eglSurface, eglContext);
    if (!result) {
      eglMakeCurrent(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (oldEglDisplay) {
        eglMakeCurrent(oldEglDisplay, oldEglDrawSurface, oldEglReadSurface, oldEglContext);
      }
      return nullptr;
    }
  }
  std::shared_ptr<EGLDevice> device = nullptr;
  auto interface = GLInterface::GetNative();
  if (interface != nullptr) {
    auto gpu = std::make_unique<EGLGPU>(std::move(interface), eglDisplay);
    device = std::shared_ptr<EGLDevice>(
        new EGLDevice(std::move(gpu), eglContext, std::move(colorSpace)));
    device->externallyOwned = externallyOwned;
    device->eglDisplay = eglDisplay;
    device->eglSurface = eglSurface;
    device->eglContext = eglContext;
    device->shareContext = shareContext;
    device = std::static_pointer_cast<EGLDevice>(Device::RegisterNative(device, {eglContext}));
  }
  if (oldEglContext != eglContext) {
    eglMakeCurrent(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (oldEglDisplay) {
      eglMakeCurrent(oldEglDisplay, oldEglDrawSurface, oldEglReadSurface, oldEglContext);
    }
  }
  return device;
}

EGLDevice::EGLDevice(std::unique_ptr<GPU> gpu, void* nativeHandle,
                     std::shared_ptr<ColorSpace> colorSpace)
    : GLDevice(std::move(gpu), nativeHandle), colorSpace(std::move(colorSpace)) {
}

EGLDevice::~EGLDevice() {
  releaseAll();
  if (externallyOwned) {
    return;
  }
  eglDestroyContext(eglDisplay, eglContext);
  if (eglSurface != nullptr) {
    eglDestroySurface(eglDisplay, eglSurface);
  }
}

bool EGLDevice::sharableWith(void* nativeContext) const {
  return nativeHandle == nativeContext || shareContext == nativeContext;
}

bool EGLDevice::onLockContext() {
  // Taken before anything else, so that only the lock it was requested for uses it: a device
  // destroyed during this call, for example after a context loss, locks itself on this thread to
  // release its resources.
  auto windowSurface = PendingWindowSurface;
  PendingWindowSurface = EGL_NO_SURFACE;
  oldEglContext = eglGetCurrentContext();
  oldEglDisplay = eglGetCurrentDisplay();
  oldEglReadSurface = eglGetCurrentSurface(EGL_READ);
  oldEglDrawSurface = eglGetCurrentSurface(EGL_DRAW);
  if (oldEglContext == eglContext) {
    // If the current context is already set by external, we don't need to switch it again.
    // The read/draw surface may be different.
    return !checkGraphicsResetStatus();
  }
  auto surface = windowSurface != EGL_NO_SURFACE ? windowSurface : eglSurface;
  auto result = eglMakeCurrent(eglDisplay, surface, surface, eglContext);
  if (!result) {
    auto error = eglGetError();
    if (error == EGL_CONTEXT_LOST) {
      LOGE("EGLDevice::onLockContext() EGL_CONTEXT_LOST detected.");
      handleContextLost();
    } else {
      LOGE("EGLDevice::onLockContext() failure result = %d error= %d", result, error);
    }
    return false;
  }
  if (checkGraphicsResetStatus()) {
    // The context is already current and Device::lockContext() does not call onUnlockContext() when
    // onLockContext() fails, so the previous binding has to be restored here. Otherwise the lost
    // context and its surface stay on the rendering thread.
    onUnlockContext();
    return false;
  }
  return true;
}

void EGLDevice::onUnlockContext() {
  if (oldEglContext == eglContext) {
    return;
  }
  auto result = eglMakeCurrent(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  if (!result) {
    auto error = eglGetError();
    if (error == EGL_CONTEXT_LOST) {
      LOGE("EGLDevice::onUnlockContext() EGL_CONTEXT_LOST detected.");
      handleContextLost();
    } else {
      LOGE("EGLDevice::onUnlockContext() failure error=%d", error);
    }
  }
  if (oldEglDisplay) {
    // 可能失败。
    eglMakeCurrent(oldEglDisplay, oldEglDrawSurface, oldEglReadSurface, oldEglContext);
  }
}

void EGLDevice::handleContextLost() {
  if (_contextLost) {
    return;
  }
  LOGE("EGLDevice::handleContextLost() Context [%p] has been permanently lost.", eglContext);
  // On EGL platforms, a GPU reset affects all contexts. Notify all registered devices.
  MarkAllContextsLost();
}

bool EGLDevice::checkGraphicsResetStatus() {
  if (graphicsResetStatus != GL_NO_ERROR) {
    return true;
  }
  auto glGPU = static_cast<GLGPU*>(_gpu);
  auto getGraphicsResetStatus = glGPU->functions()->getGraphicsResetStatus;
  if (getGraphicsResetStatus == nullptr) {
    return false;
  }
  auto status = getGraphicsResetStatus();
  if (status == GL_NO_ERROR) {
    return false;
  }
  // The GL_KHR_robustness/GL_EXT_robustness spec restricts the return value to one of the four
  // constants below. Some drivers (notably Android emulator GPU stubs) return out-of-spec values
  // such as uninitialized memory, which would otherwise trigger a false context-lost. Treat any
  // non-spec value as no reset to avoid taking down all contexts on broken drivers.
  if (status != GL_GUILTY_CONTEXT_RESET && status != GL_INNOCENT_CONTEXT_RESET &&
      status != GL_UNKNOWN_CONTEXT_RESET) {
    LOGE("EGLDevice::checkGraphicsResetStatus() ignored out-of-spec status=0x%x", status);
    return false;
  }
  graphicsResetStatus = status;
  LOGE("EGLDevice::checkGraphicsResetStatus() GPU reset detected: status=0x%x", status);
  handleContextLost();
  return true;
}

EGLSurface EGLDevice::CreateWindowSurface(EGLNativeWindowType nativeWindow, EGLConfig eglConfig,
                                          const std::shared_ptr<ColorSpace>& colorSpace) {
  if (!IsWindowColorSpaceSupported(colorSpace)) {
    LOGE(
        "EGLDevice::CreateWindowSurface() The specified ColorSpace is not supported on this "
        "platform. Rendering may have color inaccuracies.");
  }
  return MakeWindowSurface(nativeWindow, eglConfig, colorSpace);
}

Context* EGLDevice::lockContextWithSurface(EGLSurface surface) {
  PendingWindowSurface = surface;
  auto context = lockContext();
  // onLockContext() takes the surface, but a lock refused because the context is lost never
  // reaches it, and the surface must not leak into a later lock on this thread.
  PendingWindowSurface = EGL_NO_SURFACE;
  return context;
}

bool EGLDevice::recreateSurfaceIfNeeded(EGLNativeWindowType nativeWindow) {
#if defined(TGFX_USE_ANGLE)
  if (nativeWindow == nullptr) {
    return true;
  }
  EGLint surfaceWidth = 0;
  EGLint surfaceHeight = 0;
  eglQuerySurface(eglDisplay, eglSurface, EGL_WIDTH, &surfaceWidth);
  eglQuerySurface(eglDisplay, eglSurface, EGL_HEIGHT, &surfaceHeight);
  RECT rect = {};
  GetClientRect(nativeWindow, &rect);
  auto windowWidth = static_cast<int>(rect.right - rect.left);
  auto windowHeight = static_cast<int>(rect.bottom - rect.top);
  if (surfaceWidth == windowWidth && surfaceHeight == windowHeight) {
    return true;
  }
  eglDestroySurface(eglDisplay, eglSurface);
  eglSurface = CreateFixedSizeSurfaceForAngle(nativeWindow, EGLGlobals::Get()->windowConfig,
                                              EGLGlobals::Get());
  if (eglSurface == nullptr) {
    LOGE("EGLDevice::recreateSurfaceIfNeeded() CreateFixedSizeSurfaceForAngle error=%d",
         eglGetError());
    return false;
  }
  // Re-bind the new surface to the current context.
  eglMakeCurrent(eglDisplay, eglSurface, eglSurface, eglContext);
#else
  (void)nativeWindow;
#endif
  return true;
}
}  // namespace tgfx
