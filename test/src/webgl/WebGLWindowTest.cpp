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
//  license is distributed on an "AS IS" basis, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <emscripten/val.h>
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/opengl/webgl/WebGLWindow.h"
#include "utils/TestUtils.h"

namespace tgfx {
namespace {

constexpr char PRESENT_CALLS[] = "__tgfxPresentCalls";
constexpr char IDENTITY_CANVAS_ID[] = "tgfx-window-identity-test";

emscripten::val MakeTestCanvas() {
  auto canvas = emscripten::val::global("document")
                    .call<emscripten::val>("createElement", emscripten::val("canvas"));
  canvas.set("width", 64);
  canvas.set("height", 64);
  return canvas;
}

void SetCanvasSize(emscripten::val canvas, int width, int height) {
  canvas.set("width", width);
  canvas.set("height", height);
}

bool QueryWindowSize(const std::shared_ptr<WebGLWindow>& window, int* width, int* height) {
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
  context->flushAndSubmit();
  device->unlock();
  return true;
}

// Replaces the presentation entry with a counter, so a test can tell whether a window asked for a
// frame instead of letting the browser run one.
emscripten::val ReplacePresentBinding() {
  auto bindings = emscripten::val::module_property("tgfx");
  auto original = bindings["presentCanvasFrame"];
  emscripten::val::global("globalThis").set(PRESENT_CALLS, 0);
  auto counter =
      emscripten::val::global("Function").new_(emscripten::val("globalThis.__tgfxPresentCalls++"));
  bindings.set("presentCanvasFrame", counter);
  return original;
}

void RestorePresentBinding(const emscripten::val& original) {
  emscripten::val::module_property("tgfx").set("presentCanvasFrame", original);
}

int PresentCalls() {
  return emscripten::val::global("globalThis")[PRESENT_CALLS].as<int>();
}

// Draws one frame through the window so the frame reaches a submission.
void SubmitOneFrame(const std::shared_ptr<WebGLWindow>& window) {
  auto device = window->getDevice();
  auto context = device->lockContext();
  ASSERT_TRUE(context != nullptr);
  auto surface = Surface::MakeFrom(context, window);
  ASSERT_TRUE(surface != nullptr);
  surface->getCanvas()->clear(Color::White());
  context->flushAndSubmit();
  device->unlock();
}

}  // namespace

TGFX_TEST(WebGLWindowTest, PresentsOncePerSubmission) {
  auto original = ReplacePresentBinding();
  auto window = WebGLWindow::MakeFrom(MakeTestCanvas());
  ASSERT_TRUE(window != nullptr);
  SubmitOneFrame(window);
  EXPECT_EQ(PresentCalls(), 1);
  SubmitOneFrame(window);
  EXPECT_EQ(PresentCalls(), 2);
  RestorePresentBinding(original);
}

TGFX_TEST(WebGLWindowTest, DocumentCanvasIsPresentedByTheBrowser) {
  auto canvas = MakeTestCanvas();
  canvas.set("id", "tgfx-window-present-test");
  auto body = emscripten::val::global("document")["body"];
  body.call<void>("appendChild", canvas);

  auto original = ReplacePresentBinding();
  auto window = WebGLWindow::MakeFrom("#tgfx-window-present-test");
  ASSERT_TRUE(window != nullptr);
  SubmitOneFrame(window);
  EXPECT_EQ(PresentCalls(), 0);

  RestorePresentBinding(original);
  window = nullptr;
  body.call<void>("removeChild", canvas);
}

TGFX_TEST(WebGLWindowTest, MissingPresentBindingKeepsTheWindowUsable) {
  auto bindings = emscripten::val::module_property("tgfx");
  auto original = bindings["presentCanvasFrame"];
  bindings.set("presentCanvasFrame", emscripten::val::undefined());
  auto window = WebGLWindow::MakeFrom(MakeTestCanvas());
  bindings.set("presentCanvasFrame", original);
  ASSERT_TRUE(window != nullptr);
  SubmitOneFrame(window);
}

TGFX_TEST(WebGLWindowTest, SelectorWorksWithoutCanvasObjectBinding) {
  auto body = emscripten::val::global("document")["body"];
  auto canvas = MakeTestCanvas();
  canvas.set("id", IDENTITY_CANVAS_ID);
  body.call<void>("appendChild", canvas);

  auto bindings = emscripten::val::module_property("tgfx");
  auto original = bindings["createCanvasContext"];
  bindings.set("createCanvasContext", emscripten::val::undefined());
  auto window = WebGLWindow::MakeFrom(std::string("#") + IDENTITY_CANVAS_ID);
  bindings.set("createCanvasContext", original);
  body.call<void>("removeChild", canvas);
  EXPECT_TRUE(window != nullptr);
}

TGFX_TEST(WebGLWindowTest, SelectorWindowStaysBoundToOriginalCanvas) {
  auto body = emscripten::val::global("document")["body"];
  auto canvas = MakeTestCanvas();
  canvas.set("id", IDENTITY_CANVAS_ID);
  body.call<void>("appendChild", canvas);

  auto window = WebGLWindow::MakeFrom(std::string("#") + IDENTITY_CANVAS_ID);
  ASSERT_TRUE(window != nullptr);
  int width = 0;
  int height = 0;
  ASSERT_TRUE(QueryWindowSize(window, &width, &height));
  EXPECT_EQ(width, 64);
  EXPECT_EQ(height, 64);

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

TGFX_TEST(WebGLWindowTest, ZeroSizeCanvasRecoversAfterResize) {
  auto canvas = MakeTestCanvas();
  SetCanvasSize(canvas, 0, 0);
  auto window = WebGLWindow::MakeFrom(canvas);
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

TGFX_TEST(WebGLWindowTest, OffscreenCanvasResizeTracksBoundCanvas) {
  auto offscreenCanvas = emscripten::val::global("OffscreenCanvas");
  if (!offscreenCanvas.as<bool>()) {
    GTEST_SKIP() << "OffscreenCanvas is not available";
  }
  auto canvas = offscreenCanvas.new_(0, 0);
  auto window = WebGLWindow::MakeFrom(canvas);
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
