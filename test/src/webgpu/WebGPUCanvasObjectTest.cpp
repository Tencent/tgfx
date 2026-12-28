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

#include <emscripten.h>
#include <emscripten/val.h>
#include "tgfx/core/Color.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/webgpu/WebGPUDevice.h"
#include "tgfx/gpu/webgpu/WebGPUWindow.h"
#include "utils/TestUtils.h"

namespace tgfx {

constexpr char IDENTITY_CANVAS_ID[] = "tgfx-webgpu-window-identity-test";

static int ManagerEntryCount(const emscripten::val& manager) {
  auto keys = emscripten::val::global("Object").call<emscripten::val>("keys", manager["objects"]);
  return keys["length"].as<int>();
}

static emscripten::val MakeTestCanvas() {
  auto document = emscripten::val::global("document");
  auto canvas = document.call<emscripten::val>("createElement", emscripten::val("canvas"));
  canvas.set("width", 64);
  canvas.set("height", 64);
  return canvas;
}

static void SetCanvasSize(emscripten::val canvas, int width, int height) {
  canvas.set("width", width);
  canvas.set("height", height);
}

static std::shared_ptr<WebGPUDevice> MakeTestDevice() {
  auto jsDevice = emscripten::val::module_property("preinitializedWebGPUDevice");
  if (!jsDevice.as<bool>()) {
    return nullptr;
  }
  return WebGPUDevice::MakeFrom(jsDevice);
}

EM_ASYNC_JS(void, WaitForCanvasSubmission, (),
            { await Module['preinitializedWebGPUDevice'].queue.onSubmittedWorkDone(); });

static bool QueryWindowSize(const std::shared_ptr<WebGPUWindow>& window, int* width, int* height) {
  auto device = window->getDevice();
  auto context = device->lockContext();
  if (context == nullptr) {
    return false;
  }
  auto surface = Surface::MakeFrom(context, window);
  if (surface == nullptr) {
    device->unlock();
    return false;
  }
  *width = surface->width();
  *height = surface->height();
  surface->getCanvas()->clear(Color::White());
  auto submitted = context->flushAndSubmit();
  device->unlock();
  if (submitted) {
    // The next step may resize or detach the canvas. Finish this frame on the shared browser
    // queue before changing its backing store or handing the device to the next test.
    WaitForCanvasSubmission();
  }
  return submitted;
}

static void SetCanvasWidthUndefined(emscripten::val canvas) {
  auto descriptor = emscripten::val::object();
  descriptor.set("value", emscripten::val::undefined());
  descriptor.set("configurable", true);
  emscripten::val::global("Object").call<emscripten::val>("defineProperty", canvas,
                                                          emscripten::val("width"), descriptor);
}

TGFX_TEST(WebGPUCanvasObjectTest, MakeFromReleasesImportedRuntimeEntries) {
  auto jsDevice = emscripten::val::module_property("preinitializedWebGPUDevice");
  auto webgpu = emscripten::val::module_property("WebGPU");
  if (!jsDevice.as<bool>() || !webgpu.as<bool>()) {
    GTEST_SKIP() << "WebGPU device is not available";
  }

  auto deviceEntries = webgpu["mgrDevice"];
  auto queueEntries = webgpu["mgrQueue"];
  const auto deviceCount = ManagerEntryCount(deviceEntries);
  const auto queueCount = ManagerEntryCount(queueEntries);
  for (int i = 0; i < 3; ++i) {
    auto device = WebGPUDevice::MakeFrom(jsDevice);
    ASSERT_TRUE(device != nullptr);
    device.reset();
    EXPECT_EQ(ManagerEntryCount(deviceEntries), deviceCount);
    EXPECT_EQ(ManagerEntryCount(queueEntries), queueCount);
  }

  auto queue = jsDevice["queue"];
  ASSERT_TRUE(queue.as<bool>());
  queue.call<void>("submit", emscripten::val::array());
}

TGFX_TEST(WebGPUCanvasObjectTest, MakeFromRejectsMissingImportBinding) {
  auto bindings = emscripten::val::module_property("tgfx");
  auto importWebGPUDevice = bindings["importWebGPUDevice"];
  ASSERT_TRUE(importWebGPUDevice.typeOf().strictlyEquals(emscripten::val("function")));

  bindings.set("importWebGPUDevice", emscripten::val::undefined());
  auto device = WebGPUDevice::MakeFrom(emscripten::val::object());
  bindings.set("importWebGPUDevice", importWebGPUDevice);

  EXPECT_TRUE(device == nullptr);
}

TGFX_TEST(WebGPUCanvasObjectTest, WindowRejectsMissingSurfaceBinding) {
  auto jsDevice = emscripten::val::module_property("preinitializedWebGPUDevice");
  if (!jsDevice.as<bool>()) {
    GTEST_SKIP() << "WebGPU device is not available";
  }
  auto device = WebGPUDevice::MakeFrom(jsDevice);
  ASSERT_TRUE(device != nullptr);

  auto bindings = emscripten::val::module_property("tgfx");
  auto createWebGPUSurface = bindings["createWebGPUSurface"];
  ASSERT_TRUE(createWebGPUSurface.typeOf().strictlyEquals(emscripten::val("function")));

  bindings.set("createWebGPUSurface", emscripten::val::undefined());
  auto window = WebGPUWindow::MakeFrom(emscripten::val::object(), device);
  bindings.set("createWebGPUSurface", createWebGPUSurface);

  EXPECT_TRUE(window == nullptr);
}

TGFX_TEST(WebGPUCanvasObjectTest, WindowRejectsInvalidCanvasSize) {
  auto jsDevice = emscripten::val::module_property("preinitializedWebGPUDevice");
  if (!jsDevice.as<bool>()) {
    GTEST_SKIP() << "WebGPU device is not available";
  }
  auto device = WebGPUDevice::MakeFrom(jsDevice);
  ASSERT_TRUE(device != nullptr);

  auto canvas = MakeTestCanvas();
  SetCanvasWidthUndefined(canvas);
  EXPECT_TRUE(WebGPUWindow::MakeFrom(canvas, device) == nullptr);

  auto largeCanvas = MakeTestCanvas();
  auto descriptor = emscripten::val::object();
  descriptor.set("value", 2147483648.0);
  descriptor.set("configurable", true);
  emscripten::val::global("Object").call<emscripten::val>("defineProperty", largeCanvas,
                                                          emscripten::val("width"), descriptor);
  EXPECT_TRUE(WebGPUWindow::MakeFrom(largeCanvas, device) == nullptr);
}

TGFX_TEST(WebGPUCanvasObjectTest, SelectorWorksWithoutCanvasObjectBinding) {
  auto device = MakeTestDevice();
  if (device == nullptr) {
    GTEST_SKIP() << "WebGPU device is not available";
  }

  auto body = emscripten::val::global("document")["body"];
  auto canvas = MakeTestCanvas();
  canvas.set("id", IDENTITY_CANVAS_ID);
  body.call<void>("appendChild", canvas);

  auto bindings = emscripten::val::module_property("tgfx");
  auto original = bindings["createWebGPUSurface"];
  bindings.set("createWebGPUSurface", emscripten::val::undefined());
  auto window = WebGPUWindow::MakeFrom(std::string("#") + IDENTITY_CANVAS_ID, device);
  bindings.set("createWebGPUSurface", original);
  body.call<void>("removeChild", canvas);
  EXPECT_TRUE(window != nullptr);
}

TGFX_TEST(WebGPUCanvasObjectTest, WindowSelectorStaysBoundToOriginalCanvas) {
  auto device = MakeTestDevice();
  if (device == nullptr) {
    GTEST_SKIP() << "WebGPU device is not available";
  }

  auto body = emscripten::val::global("document")["body"];
  auto canvas = MakeTestCanvas();
  canvas.set("id", IDENTITY_CANVAS_ID);
  body.call<void>("appendChild", canvas);

  auto window = WebGPUWindow::MakeFrom(std::string("#") + IDENTITY_CANVAS_ID, device);
  ASSERT_TRUE(window != nullptr);
  int width = 0;
  int height = 0;
  ASSERT_TRUE(QueryWindowSize(window, &width, &height));
  EXPECT_EQ(width, 64);
  EXPECT_EQ(height, 64);

  auto canvasContext = canvas.call<emscripten::val>("getContext", emscripten::val("webgpu"));
  if (canvasContext["getConfiguration"].as<bool>()) {
    auto config = canvasContext.call<emscripten::val>("getConfiguration");
    auto gpu = emscripten::val::global("navigator")["gpu"];
    EXPECT_EQ(config["format"].as<std::string>(),
              gpu.call<std::string>("getPreferredCanvasFormat"));
  }

  auto replacement = MakeTestCanvas();
  replacement.set("id", IDENTITY_CANVAS_ID);
  SetCanvasSize(replacement, 32, 32);
  body.call<void>("removeChild", canvas);
  body.call<void>("appendChild", replacement);

  ASSERT_TRUE(QueryWindowSize(window, &width, &height));
  EXPECT_EQ(width, 64);
  EXPECT_EQ(height, 64);

  body.call<void>("removeChild", replacement);
  SetCanvasSize(canvas, 48, 40);
  ASSERT_TRUE(QueryWindowSize(window, &width, &height));
  EXPECT_EQ(width, 48);
  EXPECT_EQ(height, 40);
}

TGFX_TEST(WebGPUCanvasObjectTest, WindowZeroSizeCanvasRecoversAfterResize) {
  auto device = MakeTestDevice();
  if (device == nullptr) {
    GTEST_SKIP() << "WebGPU device is not available";
  }

  auto canvas = MakeTestCanvas();
  SetCanvasSize(canvas, 0, 0);
  auto window = WebGPUWindow::MakeFrom(canvas, device);
  ASSERT_TRUE(window != nullptr);
  int width = 0;
  int height = 0;
  EXPECT_FALSE(QueryWindowSize(window, &width, &height));

  SetCanvasSize(canvas, 64, 64);
  ASSERT_TRUE(QueryWindowSize(window, &width, &height));
  EXPECT_EQ(width, 64);
  EXPECT_EQ(height, 64);

  SetCanvasSize(canvas, 0, 0);
  EXPECT_FALSE(QueryWindowSize(window, &width, &height));

  SetCanvasSize(canvas, 32, 16);
  ASSERT_TRUE(QueryWindowSize(window, &width, &height));
  EXPECT_EQ(width, 32);
  EXPECT_EQ(height, 16);
}

TGFX_TEST(WebGPUCanvasObjectTest, WindowOffscreenCanvasResizeTracksBoundCanvas) {
  auto device = MakeTestDevice();
  if (device == nullptr) {
    GTEST_SKIP() << "WebGPU device is not available";
  }
  auto offscreenCanvas = emscripten::val::global("OffscreenCanvas");
  if (!offscreenCanvas.as<bool>()) {
    GTEST_SKIP() << "OffscreenCanvas is not available";
  }
  auto canvas = offscreenCanvas.new_(0, 0);
  auto context = canvas.call<emscripten::val>("getContext", emscripten::val("webgpu"));
  if (!context.as<bool>()) {
    GTEST_SKIP() << "OffscreenCanvas WebGPU context is not available";
  }
  auto window = WebGPUWindow::MakeFrom(canvas, device);
  ASSERT_TRUE(window != nullptr);
  int width = 0;
  int height = 0;
  EXPECT_FALSE(QueryWindowSize(window, &width, &height));

  SetCanvasSize(canvas, 64, 64);
  ASSERT_TRUE(QueryWindowSize(window, &width, &height));
  EXPECT_EQ(width, 64);
  EXPECT_EQ(height, 64);

  SetCanvasSize(canvas, 32, 16);
  ASSERT_TRUE(QueryWindowSize(window, &width, &height));
  EXPECT_EQ(width, 32);
  EXPECT_EQ(height, 16);
}

}  // namespace tgfx
