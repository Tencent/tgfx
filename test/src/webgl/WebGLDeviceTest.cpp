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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <emscripten/emscripten.h>
#include <emscripten/val.h>
#include <atomic>
#include <memory>
#include <utility>
#include <vector>
#include "gpu/opengl/GLDefines.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/GPU.h"
#include "tgfx/gpu/opengl/webgl/WebGLDevice.h"
#include "tgfx/gpu/opengl/webgl/WebGLWindow.h"
#include "utils/TestUtils.h"

namespace tgfx {

// Every canvas here is created for the test alone, so these cases do not touch the canvas that
// DevicePool builds the shared device from.
static emscripten::val MakeTestCanvas() {
  auto document = emscripten::val::global("document");
  auto canvas = document.call<emscripten::val>("createElement", emscripten::val("canvas"));
  canvas.set("width", 64);
  canvas.set("height", 64);
  return canvas;
}

EM_JS(void, SetWebGLFenceWaitStatus, (unsigned status), {
  const gl = GL.currentContext.GLctx;
  if (!status) {
    delete gl.clientWaitSync;
  } else {
    gl.clientWaitSync = function() {
      return status;
    };
  }
});

EM_JS(unsigned, CountWebGLSyncObjects, (), { return GL.syncs.filter(Boolean).length; });

EM_JS(bool, LoseCurrentWebGLContext, (), {
  const gl = GL.currentContext.GLctx;
  const extension = gl.getExtension('WEBGL_lose_context');
  if (!extension) {
    return false;
  }
  extension.loseContext();
  return gl.isContextLost();
});

namespace {
struct CountWebGLRecordingCallbacks {
  void operator()() const {
    ++*calls;
  }

  std::shared_ptr<std::atomic<int>> calls;
};
}  // namespace

TGFX_TEST(WebGLDeviceTest, QueuedSignalsCreateSyncsOnlyOnSubmit) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  ASSERT_NE(recording, nullptr);
  auto queue = context->gpu()->queue();
  auto first = queue->insertSemaphore();
  auto second = queue->insertSemaphore();
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_FALSE(first->getBackendSemaphore().isInitialized());
  EXPECT_FALSE(second->getBackendSemaphore().isInitialized());
  ASSERT_TRUE(context->submit(std::move(recording)));
  EXPECT_TRUE(first->getBackendSemaphore().isInitialized());
  EXPECT_TRUE(second->getBackendSemaphore().isInitialized());
  queue->waitUntilCompleted();
}

TGFX_TEST(WebGLDeviceTest, NotifiesPendingCallbacks) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->clear(Color::Red());
  auto earlier = context->flush();
  ASSERT_NE(earlier, nullptr);
  surface->getCanvas()->clear(Color::Blue());
  auto target = context->flush();
  ASSERT_NE(target, nullptr);

  auto calls = std::make_shared<std::atomic<int>>(0);
  CountWebGLRecordingCallbacks completion{calls};
  auto queue = context->gpu()->queue();
  SetWebGLFenceWaitStatus(GL_TIMEOUT_EXPIRED);
  EXPECT_TRUE(context->submit(std::move(earlier), false, nullptr, completion));
  EXPECT_TRUE(context->submit(std::move(target), false, nullptr, completion));
  EXPECT_EQ(calls->load(), 0);

  SetWebGLFenceWaitStatus(GL_ALREADY_SIGNALED);
  context->checkAsyncWorkCompletion();
  SetWebGLFenceWaitStatus(0);
  EXPECT_EQ(calls->load(), 2);

  surface->getCanvas()->clear(Color::Green());
  auto failed = context->flush();
  ASSERT_NE(failed, nullptr);
  SetWebGLFenceWaitStatus(GL_WAIT_FAILED);
  EXPECT_TRUE(context->submit(std::move(failed), false, nullptr, completion));
  EXPECT_EQ(calls->load(), 2);
  queue->waitUntilCompleted();
  queue->waitUntilCompleted();
  SetWebGLFenceWaitStatus(0);
  EXPECT_EQ(calls->load(), 3);
}

TGFX_TEST(WebGLDeviceTest, NotifiesPendingCallbackOnDestroy) {
  auto canvas = MakeTestCanvas();
  auto device = WebGLDevice::MakeFrom(canvas);
  ASSERT_NE(device, nullptr);
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);

  auto syncCount = CountWebGLSyncObjects();
  auto calls = std::make_shared<std::atomic<int>>(0);
  auto surface = Surface::Make(context, 16, 16);
  EXPECT_NE(surface, nullptr);
  if (surface != nullptr) {
    surface->getCanvas()->clear(Color::Red());
    auto recording = context->flush();
    EXPECT_NE(recording, nullptr);
    EXPECT_TRUE(
        context->submit(std::move(recording), false, nullptr, CountWebGLRecordingCallbacks{calls}));
    EXPECT_EQ(CountWebGLSyncObjects(), syncCount + 1);
    EXPECT_EQ(calls->load(), 0);
    surface.reset();
  }
  device->unlock();
  device.reset();
  EXPECT_EQ(CountWebGLSyncObjects(), syncCount);
  EXPECT_EQ(calls->load(), 1);
}

TGFX_TEST(WebGLDeviceTest, LostCurrentContextNotifiesPendingCallbackOnce) {
  auto device = WebGLDevice::MakeFrom(MakeTestCanvas());
  ASSERT_NE(device, nullptr);
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  auto nativeContext = emscripten_webgl_get_current_context();
  auto calls = std::make_shared<std::atomic<int>>(0);
  auto surface = Surface::Make(context, 16, 16);
  if (surface == nullptr) {
    device->unlock();
    FAIL() << "Could not create a render surface";
  }
  surface->getCanvas()->clear(Color::Red());
  auto recording = context->flush();
  EXPECT_TRUE(
      context->submit(std::move(recording), false, nullptr, CountWebGLRecordingCallbacks{calls}));
  EXPECT_EQ(calls->load(), 0);
  // Leave a separate recording unsubmitted. Abandoning queue callbacks alone cannot release it.
  surface->getCanvas()->clear(Color::Blue());
  auto deferred = context->flush();
  EXPECT_NE(deferred, nullptr);
  EXPECT_FALSE(context->pendingDrawingBuffers.empty());
  surface.reset();
  auto lost = LoseCurrentWebGLContext();
  device->unlock();
  if (!lost) {
    GTEST_SKIP() << "WEBGL_lose_context is unavailable";
  }

  ASSERT_EQ(emscripten_webgl_make_context_current(nativeContext), EMSCRIPTEN_RESULT_SUCCESS);
  for (int attempt = 0; attempt < 2; ++attempt) {
    auto reopened = device->lockContext();
    EXPECT_EQ(reopened, nullptr);
    if (reopened != nullptr) {
      device->unlock();
    }
    EXPECT_TRUE(device->lostCleanupDone);
    EXPECT_TRUE(context->pendingDrawingBuffers.empty());
    EXPECT_EQ(calls->load(), 1);
  }
  emscripten_webgl_make_context_current(0);
  device.reset();
  EXPECT_EQ(calls->load(), 1);
}

TGFX_TEST(WebGLDeviceTest, MakeFromCanvasObject) {
  auto canvas = MakeTestCanvas();
  auto device = WebGLDevice::MakeFrom(canvas);
  ASSERT_TRUE(device != nullptr);
  auto context = device->lockContext();
  ASSERT_TRUE(context != nullptr);
  device->unlock();
}

TGFX_TEST(WebGLDeviceTest, MakeFromRejectsUnusableCanvas) {
  EXPECT_TRUE(WebGLDevice::MakeFrom(emscripten::val::null()) == nullptr);
  EXPECT_TRUE(WebGLDevice::MakeFrom(emscripten::val::undefined()) == nullptr);

  auto canvas = MakeTestCanvas();
  // A canvas that already hands out a 2D context cannot hand out a WebGL one. The device cannot be
  // created, and the overload has to report that rather than letting the failure escape.
  canvas.call<emscripten::val>("getContext", emscripten::val("2d"));
  EXPECT_TRUE(WebGLDevice::MakeFrom(canvas) == nullptr);
}

TGFX_TEST(WebGLDeviceTest, MakeFromRejectsMissingJSBinding) {
  auto bindings = emscripten::val::module_property("tgfx");
  auto createCanvasContext = bindings["createCanvasContext"];
  ASSERT_TRUE(createCanvasContext.typeOf().strictlyEquals(emscripten::val("function")));

  bindings.set("createCanvasContext", emscripten::val::undefined());
  auto device = WebGLDevice::MakeFrom(MakeTestCanvas());
  bindings.set("createCanvasContext", createCanvasContext);

  EXPECT_TRUE(device == nullptr);
}

TGFX_TEST(WebGLDeviceTest, WindowRejectsInvalidCanvasSize) {
  auto canvas = MakeTestCanvas();
  auto window = WebGLWindow::MakeFrom(canvas);
  ASSERT_TRUE(window != nullptr);

  auto descriptor = emscripten::val::object();
  descriptor.set("value", emscripten::val::undefined());
  descriptor.set("configurable", true);
  emscripten::val::global("Object").call<emscripten::val>("defineProperty", canvas,
                                                          emscripten::val("width"), descriptor);

  auto device = window->getDevice();
  auto context = device->lockContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::MakeFrom(context, window);
  device->unlock();
  EXPECT_TRUE(surface == nullptr);

  auto largeCanvas = MakeTestCanvas();
  auto largeWindow = WebGLWindow::MakeFrom(largeCanvas);
  ASSERT_TRUE(largeWindow != nullptr);
  descriptor.set("value", 2147483648.0);
  emscripten::val::global("Object").call<emscripten::val>("defineProperty", largeCanvas,
                                                          emscripten::val("width"), descriptor);
  auto largeDevice = largeWindow->getDevice();
  auto largeContext = largeDevice->lockContext();
  ASSERT_TRUE(largeContext != nullptr);
  auto largeSurface = Surface::MakeFrom(largeContext, largeWindow);
  largeDevice->unlock();
  EXPECT_TRUE(largeSurface == nullptr);
}

}  // namespace tgfx
