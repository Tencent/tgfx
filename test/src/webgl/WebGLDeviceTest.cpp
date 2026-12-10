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

namespace {
struct CollectWebGLRecordingResults {
  void operator()(RecordingCompletionResult result) const {
    results->push_back(std::move(result));
  }

  std::shared_ptr<std::vector<RecordingCompletionResult>> results;
};
}  // namespace

TGFX_TEST(WebGLDeviceTest, ReportsQueueProgressAndFenceFailure) {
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

  auto results = std::make_shared<std::vector<RecordingCompletionResult>>();
  CollectWebGLRecordingResults completion{results};
  auto queue = context->gpu()->queue();
  SetWebGLFenceWaitStatus(GL_TIMEOUT_EXPIRED);
  EXPECT_TRUE(context->submit(std::move(earlier), false, nullptr, completion));
  EXPECT_TRUE(context->submit(std::move(target), false, nullptr, completion));
  EXPECT_TRUE(results->empty());

  SetWebGLFenceWaitStatus(GL_ALREADY_SIGNALED);
  queue->waitUntilCompleted();
  SetWebGLFenceWaitStatus(0);
  ASSERT_EQ(results->size(), 2u);
  EXPECT_EQ((*results)[0].status, RecordingCompletionStatus::QueueProgress);
  EXPECT_EQ((*results)[1].status, RecordingCompletionStatus::QueueProgress);

  surface->getCanvas()->clear(Color::Green());
  auto failed = context->flush();
  ASSERT_NE(failed, nullptr);
  SetWebGLFenceWaitStatus(GL_WAIT_FAILED);
  EXPECT_TRUE(context->submit(std::move(failed), false, nullptr, completion));
  EXPECT_EQ(results->size(), 2u);
  queue->waitUntilCompleted();
  queue->waitUntilCompleted();
  SetWebGLFenceWaitStatus(0);
  ASSERT_EQ(results->size(), 3u);
  const auto& result = results->back();
  EXPECT_EQ(result.status, RecordingCompletionStatus::Error);
  EXPECT_EQ(result.errorDomain, "OpenGL");
  EXPECT_EQ(result.errorCode, GL_WAIT_FAILED);
}

TGFX_TEST(WebGLDeviceTest, ReleasesPendingProgressFenceOnDestroy) {
  auto canvas = MakeTestCanvas();
  auto device = WebGLDevice::MakeFrom(canvas);
  ASSERT_NE(device, nullptr);
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);

  auto syncCount = CountWebGLSyncObjects();
  auto results = std::make_shared<std::vector<RecordingCompletionResult>>();
  auto surface = Surface::Make(context, 16, 16);
  EXPECT_NE(surface, nullptr);
  if (surface != nullptr) {
    surface->getCanvas()->clear(Color::Red());
    auto recording = context->flush();
    EXPECT_NE(recording, nullptr);
    EXPECT_TRUE(context->submit(std::move(recording), false, nullptr,
                                CollectWebGLRecordingResults{results}));
    EXPECT_EQ(CountWebGLSyncObjects(), syncCount + 1);
    EXPECT_TRUE(results->empty());
    surface.reset();
  }
  device->unlock();
  device.reset();
  EXPECT_EQ(CountWebGLSyncObjects(), syncCount);
  EXPECT_TRUE(results->empty());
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
