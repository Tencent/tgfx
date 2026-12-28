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

#include "tgfx/gpu/webgpu/WebGPUDevice.h"
#include <emscripten/emscripten.h>
#include <emscripten/html5_webgpu.h>
#include <webgpu/webgpu.h>
#include <cstdint>
#ifdef __EMSCRIPTEN_PTHREADS__
#include <emscripten/threading.h>
#endif
#include "WebGPUGPU.h"
#include "core/utils/Log.h"
#include "platform/web/WebJSBindings.h"

namespace tgfx {

static void OnUncapturedError(WGPUErrorType type, const char* message, void*) {
  const char* typeStr = "Unknown";
  switch (type) {
    case WGPUErrorType_Validation:
      typeStr = "Validation";
      break;
    case WGPUErrorType_OutOfMemory:
      typeStr = "OutOfMemory";
      break;
    case WGPUErrorType_Internal:
      typeStr = "Internal";
      break;
    case WGPUErrorType_DeviceLost:
      typeStr = "DeviceLost";
      break;
    default:
      break;
  }
  LOGE("[WebGPU] Uncaptured %s error: %s", typeStr, message ? message : "(no message)");
}

// emscripten_webgpu_get_device() aborts rather than returning null when
// Module.preinitializedWebGPUDevice is absent, so probe for it first.
// clang-format off
EM_JS(int, WebGPUHasPreinitializedDevice, (), {
  return (typeof Module !== "undefined" && !!Module["preinitializedWebGPUDevice"]) ? 1 : 0;
});

// A GPUDevice can have many wrappers, each on the JS thread that owns the device.
// Subscribe once and remove each wrapper before its address can be reused.
using LossCallback = void (*)(WebGPUDevice*);
EM_JS_DEPS(webgpu_loss, "$getWasmTableEntry,$callUserCallback");
EM_JS(void, SetWebGPULossCallback, (void* handle, WebGPUDevice* owner, LossCallback notify), {
  const device = WebGPU.mgrDevice.get(handle);
  const watchers = WebGPU.tgfxLossWatchers ||= new WeakMap();
  let owners = watchers.get(device);
  if (!notify) {
    owners?.delete(owner);
    return;
  }
  if (owners === null) {
    getWasmTableEntry(notify)(owner);
    return;
  }
  if (!owners) {
    owners = new Set();
    watchers.set(device, owners);
    device.lost.then(() => callUserCallback(() => {
      watchers.set(device, null);
      for (const wrapper of owners) getWasmTableEntry(notify)(wrapper);
    }));
  }
  owners.add(owner);
});
// clang-format on

static bool CanGetPreinitializedDevice() {
#ifdef __EMSCRIPTEN_PTHREADS__
  if (!emscripten_is_main_runtime_thread()) {
    LOGE(
        "[WebGPU] WebGPUDevice::Make() is only available on the main runtime thread, use "
        "WebGPUDevice::MakeFrom() with the device owned by this thread!");
    return false;
  }
#endif
  if (WebGPUHasPreinitializedDevice() == 0) {
    LOGE("[WebGPU] Module.preinitializedWebGPUDevice is not set, WebGPUDevice::Make() failed!");
    return false;
  }
  return true;
}

std::shared_ptr<WebGPUDevice> WebGPUDevice::Make() {
  if (!CanGetPreinitializedDevice()) {
    return nullptr;
  }
  auto wgpuDevice = emscripten_webgpu_get_device();
  if (wgpuDevice == nullptr) {
    return nullptr;
  }
  wgpuDeviceSetUncapturedErrorCallback(wgpuDevice, OnUncapturedError, nullptr);
  auto gpu = WebGPUGPU::Make(wgpuDevice, false);
  if (gpu == nullptr) {
    wgpuDeviceRelease(wgpuDevice);
    return nullptr;
  }
  auto device = std::shared_ptr<WebGPUDevice>(new WebGPUDevice(std::move(gpu)));
  return device;
}

std::shared_ptr<WebGPUDevice> WebGPUDevice::MakeFrom(void* device) {
  return MakeFromHandle(device, false);
}

std::shared_ptr<WebGPUDevice> WebGPUDevice::MakeFromHandle(void* device,
                                                           bool ownsRuntimeRegistration) {
  if (device == nullptr) {
    return nullptr;
  }
  auto wgpuDevice = static_cast<WGPUDevice>(device);
  wgpuDeviceSetUncapturedErrorCallback(wgpuDevice, OnUncapturedError, nullptr);
  auto gpu = WebGPUGPU::Make(wgpuDevice, true, ownsRuntimeRegistration);
  if (gpu == nullptr) {
    return nullptr;
  }
  auto webgpuDevice = std::shared_ptr<WebGPUDevice>(new WebGPUDevice(std::move(gpu)));
  return webgpuDevice;
}

std::shared_ptr<WebGPUDevice> WebGPUDevice::MakeFrom(emscripten::val device) {
  if (!device.as<bool>()) {
    return nullptr;
  }
  if (!HasWebJSBinding("importWebGPUDevice")) {
    LOGE("WebGPUDevice::MakeFrom The JS binding does not export importWebGPUDevice.");
    return nullptr;
  }
  // Register the GPUDevice with the WebGPU runtime and get the handle to render with. The runtime
  // resolves the command queue through the device entry, so the queue has to be registered next to
  // it, and the returned handle is the WGPUDevice to pass to MakeFrom().
  auto handle = emscripten::val::module_property("tgfx").call<int>(
      "importWebGPUDevice", emscripten::val::module_property("WebGPU"), device);
  if (handle <= 0) {
    LOGE("WebGPUDevice::MakeFrom importWebGPUDevice error");
    return nullptr;
  }
  return MakeFromHandle(reinterpret_cast<void*>(static_cast<uintptr_t>(handle)), true);
}

void WebGPUDevice::OnDeviceLost(WebGPUDevice* device) {
  device->markContextLost();
}

WebGPUDevice::WebGPUDevice(std::unique_ptr<WebGPUGPU> gpu) : Device(std::move(gpu)) {
  SetWebGPULossCallback(webgpuDevice(), this, OnDeviceLost);
}

WebGPUDevice::~WebGPUDevice() {
  SetWebGPULossCallback(webgpuDevice(), this, nullptr);
  static_cast<WebGPUGPU*>(_gpu)->releaseAll(true);
}

void WebGPUDevice::onUnlockContext() {
  // Lost contexts release their caches before unlock and will never submit again.
  if (isContextLost()) {
    static_cast<WebGPUGPU*>(_gpu)->processUnreferencedResources();
  }
}

void* WebGPUDevice::webgpuDevice() const {
  return static_cast<WebGPUGPU*>(_gpu)->device();
}

}  // namespace tgfx
