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
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <thread>
#include <utility>
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/d3d12/D3D12Device.h"
#include "tgfx/gpu/d3d12/D3D12Window.h"
#include "utils/TestUtils.h"

namespace tgfx {
namespace {

constexpr wchar_t TestWindowClassName[] = L"TGFXTestD3D12WindowLifetime";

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

std::shared_ptr<D3D12Window> MakeTestWindow(HWND hwnd,
                                            const std::shared_ptr<D3D12Device>& device) {
  return D3D12Window::MakeForHwnd(hwnd, device, nullptr, false);
}

bool DrawAndCheckColor(const std::shared_ptr<D3D12Window>& window, const Color& color) {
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
  surface->getCanvas()->clear(color);
  uint8_t pixel[4] = {};
  auto info = ImageInfo::Make(1, 1, ColorType::RGBA_8888, AlphaType::Premultiplied);
  auto result = surface->readPixels(info, pixel, 0, 0);
  surface.reset();
  device->unlock();
  if (!result) {
    return false;
  }
  auto expectedRed = static_cast<int>(std::lround(color.red * 255.0f));
  auto expectedGreen = static_cast<int>(std::lround(color.green * 255.0f));
  auto expectedBlue = static_cast<int>(std::lround(color.blue * 255.0f));
  auto expectedAlpha = static_cast<int>(std::lround(color.alpha * 255.0f));
  return std::abs(pixel[0] - expectedRed) <= 1 && std::abs(pixel[1] - expectedGreen) <= 1 &&
         std::abs(pixel[2] - expectedBlue) <= 1 && std::abs(pixel[3] - expectedAlpha) <= 1;
}

void ReleaseWindow(std::shared_ptr<D3D12Window> window) {
  window.reset();
}

void ReleaseWindowAndSignal(std::shared_ptr<D3D12Window> window, std::promise<void>* released) {
  window.reset();
  released->set_value();
}

}  // namespace

TGFX_TEST(D3D12WindowLifetimeTest, SharedDeviceWindowTeardownKeepsSiblingUsable) {
  auto device = std::static_pointer_cast<D3D12Device>(DevicePool::Make());
  if (device == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto hwndA = CreateTestWindow(64, 64);
  auto hwndB = CreateTestWindow(64, 64);
  ASSERT_NE(hwndA, nullptr);
  ASSERT_NE(hwndB, nullptr);
  auto windowA = MakeTestWindow(hwndA, device);
  auto windowB = MakeTestWindow(hwndB, device);
  if (windowA == nullptr || windowB == nullptr) {
    windowA.reset();
    windowB.reset();
    DestroyWindow(hwndA);
    DestroyWindow(hwndB);
    GTEST_SKIP() << "Could not create D3D12 test windows";
  }
  EXPECT_TRUE(DrawAndCheckColor(windowA, Color::Red()));
  EXPECT_TRUE(DrawAndCheckColor(windowB, Color::Green()));

  windowA.reset();
  DestroyWindow(hwndA);
  hwndA = nullptr;

  EXPECT_TRUE(DrawAndCheckColor(windowB, Color::Blue()));

  SetWindowPos(hwndB, nullptr, 0, 0, 96, 80, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  EXPECT_TRUE(DrawAndCheckColor(windowB, Color::Green()));

  windowB.reset();
  DestroyWindow(hwndB);
  hwndB = nullptr;

  auto hwndC = CreateTestWindow(64, 64);
  ASSERT_NE(hwndC, nullptr);
  auto windowC = MakeTestWindow(hwndC, device);
  ASSERT_NE(windowC, nullptr);
  EXPECT_TRUE(DrawAndCheckColor(windowC, Color::Red()));
  windowC.reset();
  DestroyWindow(hwndC);
}

TGFX_TEST(D3D12WindowLifetimeTest, WindowTeardownInsideLockedContextDoesNotDeadlock) {
  auto device = std::static_pointer_cast<D3D12Device>(DevicePool::Make());
  if (device == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto hwndA = CreateTestWindow(64, 64);
  auto hwndB = CreateTestWindow(64, 64);
  ASSERT_NE(hwndA, nullptr);
  ASSERT_NE(hwndB, nullptr);
  auto windowA = MakeTestWindow(hwndA, device);
  auto windowB = MakeTestWindow(hwndB, device);
  if (windowA == nullptr || windowB == nullptr) {
    windowA.reset();
    windowB.reset();
    DestroyWindow(hwndA);
    DestroyWindow(hwndB);
    GTEST_SKIP() << "Could not create D3D12 test windows";
  }
  EXPECT_TRUE(DrawAndCheckColor(windowA, Color::Red()));
  EXPECT_TRUE(DrawAndCheckColor(windowB, Color::Green()));

  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  windowA.reset();
  device->unlock();
  DestroyWindow(hwndA);

  EXPECT_TRUE(DrawAndCheckColor(windowB, Color::Blue()));
  windowB.reset();
  DestroyWindow(hwndB);
}

TGFX_TEST(D3D12WindowLifetimeTest, WindowTeardownFromWorkerThreadKeepsSiblingUsable) {
  auto device = std::static_pointer_cast<D3D12Device>(DevicePool::Make());
  if (device == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto hwndA = CreateTestWindow(64, 64);
  auto hwndB = CreateTestWindow(64, 64);
  ASSERT_NE(hwndA, nullptr);
  ASSERT_NE(hwndB, nullptr);
  auto windowA = MakeTestWindow(hwndA, device);
  auto windowB = MakeTestWindow(hwndB, device);
  if (windowA == nullptr || windowB == nullptr) {
    windowA.reset();
    windowB.reset();
    DestroyWindow(hwndA);
    DestroyWindow(hwndB);
    GTEST_SKIP() << "Could not create D3D12 test windows";
  }
  EXPECT_TRUE(DrawAndCheckColor(windowA, Color::Red()));
  EXPECT_TRUE(DrawAndCheckColor(windowB, Color::Green()));

  std::thread worker(ReleaseWindow, std::move(windowA));
  worker.join();
  DestroyWindow(hwndA);

  EXPECT_TRUE(DrawAndCheckColor(windowB, Color::Blue()));
  windowB.reset();
  DestroyWindow(hwndB);
}

TGFX_TEST(D3D12WindowLifetimeTest, WorkerTeardownCompletesWhileMainThreadHoldsContext) {
  auto device = std::static_pointer_cast<D3D12Device>(DevicePool::Make());
  if (device == nullptr) {
    GTEST_SKIP() << "D3D12 backend not available";
  }
  auto hwndA = CreateTestWindow(64, 64);
  auto hwndB = CreateTestWindow(64, 64);
  ASSERT_NE(hwndA, nullptr);
  ASSERT_NE(hwndB, nullptr);
  auto windowA = D3D12Window::MakeForComposition(hwndA, device, nullptr, false);
  auto windowB = MakeTestWindow(hwndB, device);
  if (windowA == nullptr || windowB == nullptr) {
    windowA.reset();
    windowB.reset();
    DestroyWindow(hwndA);
    DestroyWindow(hwndB);
    GTEST_SKIP() << "Could not create D3D12 test windows";
  }
  EXPECT_TRUE(DrawAndCheckColor(windowA, Color::Red()));
  EXPECT_TRUE(DrawAndCheckColor(windowB, Color::Green()));

  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  std::promise<void> released;
  auto releasedFuture = released.get_future();
  std::thread worker(ReleaseWindowAndSignal, std::move(windowA), &released);
  auto status = releasedFuture.wait_for(std::chrono::seconds(10));
  if (status != std::future_status::ready) {
    device->unlock();
    worker.join();
    DestroyWindow(hwndA);
    windowB.reset();
    DestroyWindow(hwndB);
    FAIL() << "D3D12Window teardown blocked while the main thread holds the context";
  }
  worker.join();
  device->unlock();
  DestroyWindow(hwndA);

  EXPECT_TRUE(DrawAndCheckColor(windowB, Color::Blue()));
  windowB.reset();
  DestroyWindow(hwndB);
}

}  // namespace tgfx

#endif
