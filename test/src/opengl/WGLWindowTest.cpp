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

#ifdef _WIN32

#include <windows.h>
#include <memory>
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/opengl/wgl/WGLWindow.h"
#include "utils/TestUtils.h"

namespace tgfx {
namespace {

constexpr wchar_t TestWindowClassName[] = L"TGFXTestWGLWindowLifetime";

HWND CreateTestWindow(int width, int height) {
  static bool registered = false;
  auto instance = GetModuleHandleW(nullptr);
  if (!registered) {
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = DefWindowProcW;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = TestWindowClassName;
    if (RegisterClassExW(&windowClass) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
      registered = true;
    }
  }
  if (!registered) {
    return nullptr;
  }
  return CreateWindowExW(0, TestWindowClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, width, height,
                         nullptr, nullptr, instance, nullptr);
}

bool RenderOneFrame(const std::shared_ptr<WGLWindow>& window) {
  auto device = window->getDevice();
  if (device == nullptr) {
    return false;
  }
  auto context = device->lockContext();
  if (context == nullptr) {
    return false;
  }
  auto surface = Surface::MakeFrom(context, window);
  if (surface == nullptr) {
    device->unlock();
    return false;
  }
  surface->getCanvas()->clear(Color::Red());
  auto result = context->flushAndSubmit(true);
  surface.reset();
  device->unlock();
  return result;
}

}  // namespace

TGFX_TEST(WGLWindowLifetimeTest, RecreateWindowOnSameNativeHandle) {
  auto hwnd = CreateTestWindow(64, 64);
  ASSERT_NE(hwnd, nullptr);
  auto firstWindow = WGLWindow::MakeFrom(hwnd, nullptr, nullptr, false);
  if (firstWindow == nullptr) {
    DestroyWindow(hwnd);
    GTEST_SKIP() << "WGL backend not available";
  }
  EXPECT_TRUE(RenderOneFrame(firstWindow));
  firstWindow.reset();

  auto secondWindow = WGLWindow::MakeFrom(hwnd, nullptr, nullptr, false);
  EXPECT_NE(secondWindow, nullptr);
  if (secondWindow != nullptr) {
    EXPECT_TRUE(RenderOneFrame(secondWindow));
    secondWindow.reset();
  }
  DestroyWindow(hwnd);
}

TGFX_TEST(WGLWindowLifetimeTest, ReleaseWindowBeforeDestroyingNativeHandle) {
  auto firstHandle = CreateTestWindow(64, 64);
  ASSERT_NE(firstHandle, nullptr);
  auto firstWindow = WGLWindow::MakeFrom(firstHandle, nullptr, nullptr, false);
  if (firstWindow == nullptr) {
    DestroyWindow(firstHandle);
    GTEST_SKIP() << "WGL backend not available";
  }
  EXPECT_TRUE(RenderOneFrame(firstWindow));
  firstWindow.reset();
  DestroyWindow(firstHandle);

  auto secondHandle = CreateTestWindow(64, 64);
  ASSERT_NE(secondHandle, nullptr);
  auto secondWindow = WGLWindow::MakeFrom(secondHandle, nullptr, nullptr, false);
  ASSERT_NE(secondWindow, nullptr);
  EXPECT_TRUE(RenderOneFrame(secondWindow));
  secondWindow.reset();
  DestroyWindow(secondHandle);
}

}  // namespace tgfx

#endif
