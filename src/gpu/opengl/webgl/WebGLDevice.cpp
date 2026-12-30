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
#include "tgfx/gpu/opengl/webgl/WebGLDevice.h"
#include <emscripten/val.h>
#include "core/utils/Log.h"
#include "gpu/DeviceRegistry.h"
#include "gpu/opengl/webgl/WebGLGPU.h"
#include "platform/web/WebJSBindings.h"
#include "platform/web/WebNamedColorSpace.h"

namespace tgfx {

static void InitContextAttributes(EmscriptenWebGLContextAttributes* attrs) {
  emscripten_webgl_init_context_attributes(attrs);
  attrs->depth = EM_FALSE;
  attrs->stencil = EM_FALSE;
  attrs->antialias = EM_FALSE;
  attrs->powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
  attrs->enableExtensionsByDefault = EM_TRUE;
  attrs->majorVersion = 2;
  attrs->minorVersion = 0;
}

// Mirrors the attribute object that emscripten_webgl_create_context() builds internally before
// handing it to GL.createContext(). The property names are the same as the struct field names;
// only the power preference has to be turned into its string form.
static emscripten::val ToContextAttributes(const EmscriptenWebGLContextAttributes& attrs) {
  static const char* POWER_PREFERENCES[] = {"default", "low-power", "high-performance"};
  auto powerPreference = static_cast<size_t>(attrs.powerPreference);
  auto result = emscripten::val::object();
  result.set("alpha", attrs.alpha);
  result.set("depth", attrs.depth);
  result.set("stencil", attrs.stencil);
  result.set("antialias", attrs.antialias);
  result.set("premultipliedAlpha", attrs.premultipliedAlpha);
  result.set("preserveDrawingBuffer", attrs.preserveDrawingBuffer);
  result.set("powerPreference", POWER_PREFERENCES[powerPreference < 3 ? powerPreference : 0]);
  result.set("failIfMajorPerformanceCaveat", attrs.failIfMajorPerformanceCaveat);
  result.set("majorVersion", attrs.majorVersion);
  result.set("minorVersion", attrs.minorVersion);
  result.set("enableExtensionsByDefault", attrs.enableExtensionsByDefault);
  result.set("explicitSwapControl", attrs.explicitSwapControl);
  result.set("proxyContextToMainThread", static_cast<int>(attrs.proxyContextToMainThread));
  result.set("renderViaOffscreenBackBuffer", attrs.renderViaOffscreenBackBuffer);
  return result;
}

void* GLDevice::CurrentNativeHandle() {
  return reinterpret_cast<void*>(emscripten_webgl_get_current_context());
}

std::shared_ptr<GLDevice> GLDevice::Current() {
  auto context = emscripten_webgl_get_current_context();
  auto glDevice = GLDevice::Get(reinterpret_cast<void*>(context));
  if (glDevice) {
    return std::static_pointer_cast<WebGLDevice>(glDevice);
  }
  return WebGLDevice::Wrap(context, true);
}

std::shared_ptr<GLDevice> GLDevice::Make(void*) {
  return nullptr;
}

std::shared_ptr<WebGLDevice> WebGLDevice::MakeFrom(const std::string& canvasID,
                                                   std::shared_ptr<ColorSpace> colorSpace) {
  EmscriptenWebGLContextAttributes attrs;
  InitContextAttributes(&attrs);
  auto context = emscripten_webgl_create_context(canvasID.c_str(), &attrs);
  if (context == 0) {
    LOGE("WebGLDevice::MakeFrom emscripten_webgl_create_context 2.0 error");
    return nullptr;
  }
  return MakeFromContext(context, std::move(colorSpace));
}

std::shared_ptr<WebGLDevice> WebGLDevice::MakeFrom(emscripten::val canvas,
                                                   std::shared_ptr<ColorSpace> colorSpace) {
  if (!canvas.as<bool>()) {
    LOGE("WebGLDevice::MakeFrom The canvas is null.");
    return nullptr;
  }
  if (!HasWebJSBinding("createCanvasContext")) {
    LOGE("WebGLDevice::MakeFrom The JS binding does not export createCanvasContext.");
    return nullptr;
  }
  EmscriptenWebGLContextAttributes attrs;
  InitContextAttributes(&attrs);
  auto handle = emscripten::val::module_property("tgfx").call<int>(
      "createCanvasContext", emscripten::val::module_property("GL"), canvas,
      ToContextAttributes(attrs));
  if (handle <= 0) {
    LOGE("WebGLDevice::MakeFrom createCanvasContext error");
    return nullptr;
  }
  return MakeFromContext(static_cast<EMSCRIPTEN_WEBGL_CONTEXT_HANDLE>(handle),
                         std::move(colorSpace));
}

std::shared_ptr<WebGLDevice> WebGLDevice::MakeFromContext(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context,
                                                          std::shared_ptr<ColorSpace> colorSpace) {
  auto oldContext = emscripten_webgl_get_current_context();
  auto result = emscripten_webgl_make_context_current(context);
  if (result != EMSCRIPTEN_RESULT_SUCCESS) {
    emscripten_webgl_destroy_context(context);
    if (oldContext) {
      emscripten_webgl_make_context_current(oldContext);
    }
    return nullptr;
  }
  auto cs = ToWebNamedColorSpace(colorSpace);
  bool isColorSpaceSupport = emscripten::val::module_property("tgfx").call<bool>(
      "setColorSpace", emscripten::val::module_property("GL"), static_cast<int>(cs));
  if (!isColorSpaceSupport) {
    LOGE(
        "WebGLDevice::MakeFrom() The specified ColorSpace is not supported on this platform. "
        "Rendering may have color inaccuracies.");
  }
  emscripten_webgl_make_context_current(0);
  if (oldContext) {
    emscripten_webgl_make_context_current(oldContext);
  }
  return WebGLDevice::Wrap(context, false);
}

std::shared_ptr<WebGLDevice> WebGLDevice::Wrap(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE webglContext,
                                               bool externallyOwned) {
  if (webglContext == 0) {
    return nullptr;
  }
  auto oldContext = emscripten_webgl_get_current_context();
  if (oldContext != webglContext) {
    auto result = emscripten_webgl_make_context_current(webglContext);
    if (result != EMSCRIPTEN_RESULT_SUCCESS) {
      emscripten_webgl_make_context_current(0);
      if (oldContext) {
        emscripten_webgl_make_context_current(oldContext);
      }
      return nullptr;
    }
  }
  std::shared_ptr<WebGLDevice> device = nullptr;
  auto interface = GLInterface::GetNative();
  if (interface != nullptr) {
    auto gpu = std::make_unique<WebGLGPU>(std::move(interface));
    device = std::shared_ptr<WebGLDevice>(new WebGLDevice(std::move(gpu), webglContext));
    device->externallyOwned = externallyOwned;
    device->context = webglContext;
    device = std::static_pointer_cast<WebGLDevice>(
        Device::RegisterNative(device, {reinterpret_cast<const void*>(webglContext)}));
  }

  if (oldContext != webglContext) {
    emscripten_webgl_make_context_current(0);
    if (oldContext) {
      emscripten_webgl_make_context_current(oldContext);
    }
  }
  return device;
}

WebGLDevice::WebGLDevice(std::unique_ptr<GPU> gpu, EMSCRIPTEN_WEBGL_CONTEXT_HANDLE nativeHandle)
    : GLDevice(std::move(gpu), reinterpret_cast<void*>(nativeHandle)) {
}

WebGLDevice::~WebGLDevice() {
  releaseAll();
  if (externallyOwned) {
    return;
  }
  emscripten_webgl_destroy_context(context);
}

bool WebGLDevice::onLockContext() {
  oldContext = emscripten_webgl_get_current_context();
  if (oldContext != context) {
    auto result = emscripten_webgl_make_context_current(context);
    if (result != EMSCRIPTEN_RESULT_SUCCESS) {
      LOGE("WebGLDevice::onLockContext failure result = %d", result);
      emscripten_webgl_make_context_current(oldContext);
      return false;
    }
  }
  if (emscripten_is_webgl_context_lost(context)) {
    if (oldContext != context) {
      emscripten_webgl_make_context_current(oldContext);
    }
    notifyContextLost();
    // Detach GL objects without issuing GL calls before dropping the cached CPU references.
    static_cast<WebGLGPU*>(_gpu)->releaseAll(false);
    flushLostCleanupLocked();
    return false;
  }
  return true;
}

void WebGLDevice::onUnlockContext() {
  emscripten_webgl_make_context_current(0);
  if (oldContext) {
    emscripten_webgl_make_context_current(oldContext);
  }
}

bool WebGLDevice::sharableWith(void* nativeContext) const {
  return nativeHandle == nativeContext;
}
}  // namespace tgfx
