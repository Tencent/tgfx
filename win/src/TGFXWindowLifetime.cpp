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

#include "TGFXWindow.h"
#include <cassert>
#include "hello2d/AppHost.h"
#include "hello2d/LayerBuilder.h"

namespace hello2d {
static constexpr LPCWSTR ClassName = L"TGFXWindow";
static constexpr UINT ReleaseHandle = WM_APP + 2;
static thread_local int openWindows = 0;
static thread_local bool quitWhenIdle = false;

// The GPU may keep this token after TGFXWindow has detached. It never owns a Device or Window.
struct NativeWindowOwner {
  HWND handle = nullptr;

  ~NativeWindowOwner() {
    if (!handle) {
      return;
    }
    if (GetWindowThreadProcessId(handle, nullptr) == GetCurrentThreadId()) {
      SendMessage(handle, ReleaseHandle, 0, 0);
    } else {
      PostMessage(handle, ReleaseHandle, 0, 0);
    }
  }
};

TGFXWindow::TGFXWindow() {
  createAppHost();
}

TGFXWindow::~TGFXWindow() {
  destroy(false);
}

bool TGFXWindow::open() {
  destroy(false);
  if (displayList == nullptr) {
    createDisplayList();
  }
  WNDCLASS windowClass = RegisterWindowClass();
  auto pixelRatio = getPixelRatio();
  int initWidth = static_cast<int>(pixelRatio * 800);
  int initHeight = static_cast<int>(pixelRatio * 600);
  HWND handle =
      CreateWindowEx(WS_EX_APPWINDOW, windowClass.lpszClassName, L"Hello2D", WS_OVERLAPPEDWINDOW, 0,
                     0, initWidth, initHeight, nullptr, nullptr, windowClass.hInstance, nullptr);
  if (handle == nullptr) {
    return false;
  }
  nativeOwner = std::make_shared<NativeWindowOwner>();
  nativeOwner->handle = handle;
  ++openWindows;
  quitWhenIdle = false;
  windowHandle = handle;
  closePending = false;
  SetWindowLongPtr(handle, 0, TRUE);
  SetWindowLongPtr(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  RegisterTouchWindow(handle, 0);
  centerAndShow();
  ShowWindow(handle, SW_SHOW);
  RECT rect = {};
  GetClientRect(handle, &rect);
  lastSurfaceWidth = static_cast<int>(rect.right - rect.left);
  lastSurfaceHeight = static_cast<int>(rect.bottom - rect.top);
  isDrawing = true;
  updateZoomScaleAndOffset();
  updateLayerTree();
  applyCenteringTransform();
  ::InvalidateRect(handle, nullptr, FALSE);
  UpdateWindow(handle);
  return true;
}

WNDCLASS TGFXWindow::RegisterWindowClass() {
  static const WNDCLASS windowClass = [] {
    WNDCLASS info = {};
    // A nonzero slot marks a counted HWND, including one detached during Vulkan retirement.
    info.cbWndExtra = sizeof(LONG_PTR);
    info.hCursor = LoadCursor(nullptr, IDC_ARROW);
    info.lpszClassName = ClassName;
    info.style = CS_HREDRAW | CS_VREDRAW | CS_OWNDC;
    info.hInstance = GetModuleHandle(nullptr);
    info.hIcon = LoadIcon(info.hInstance, L"IDI_ICON1");
    info.lpfnWndProc = WndProc;
    RegisterClass(&info);
    return info;
  }();
  return windowClass;
}

LRESULT CALLBACK TGFXWindow::WndProc(HWND hwnd, UINT message, WPARAM wparam,
                                     LPARAM lparam) noexcept {
  auto self = reinterpret_cast<TGFXWindow*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));
  auto counted = GetWindowLongPtr(hwnd, 0);
  if (message == WM_DESTROY && counted) {
    SetWindowLongPtr(hwnd, 0, 0);
    if (self) {
      // The host called DestroyWindow directly. Never destroy the same HWND twice.
      SetWindowLongPtr(hwnd, GWLP_USERDATA, 0);
      self->windowHandle = nullptr;
      self->nativeOwner->handle = nullptr;
      self->nativeOwner.reset();
      if (!self->painting) {
        self->releaseRenderResources();
      }
    }
    quitWhenIdle |= counted == TRUE;
    if (--openWindows == 0 && quitWhenIdle) {
      PostQuitMessage(0);
    }
    return 0;
  }
  if (!self) {
    if (counted && message == ReleaseHandle) {
      DestroyWindow(hwnd);
      return 0;
    }
    if (counted && message == WM_CLOSE) {
      return 0;
    }
    return DefWindowProc(hwnd, message, wparam, lparam);
  }
  switch (message) {
    case WM_CLOSE:
      // Present can pump messages while draw() owns the Context. Finish painting first.
      if (self->painting) {
        self->closePending = true;
      } else {
        self->destroy(true);
      }
      return 0;
    case WM_ACTIVATE:
      self->isDrawing = LOWORD(wparam) != WA_INACTIVE;
      if (self->isDrawing) {
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    case WM_SIZE:
      // Defer all surface changes to WM_PAINT, including synchronous resize during Present.
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;
    case WM_PAINT: {
      PAINTSTRUCT ps = {};
      BeginPaint(hwnd, &ps);
      if (!self->isDrawing || self->painting || self->windowHandle != hwnd) {
        EndPaint(hwnd, &ps);
        return 0;
      }
      self->painting = true;
      RECT rect = {};
      GetClientRect(hwnd, &rect);
      int width = static_cast<int>(rect.right - rect.left);
      int height = static_cast<int>(rect.bottom - rect.top);
      if (width != self->lastSurfaceWidth || height != self->lastSurfaceHeight) {
        self->lastSurfaceWidth = width;
        self->lastSurfaceHeight = height;
        self->applyCenteringTransform();
        self->surface.reset();
      }
      self->draw();
      EndPaint(hwnd, &ps);
      self->painting = false;
      if (self->windowHandle == nullptr) {
        self->releaseRenderResources();
      } else if (self->closePending) {
        self->destroy(true);
      } else if (width > 0 && height > 0 &&
                 (!self->surface || self->displayList->hasContentChanged())) {
        InvalidateRect(hwnd, nullptr, FALSE);
      }
      return 0;
    }
  }
  return self->handleMessage(hwnd, message, wparam, lparam);
}

void TGFXWindow::releaseRenderResources() {
  surface.reset();
  contentLayer.reset();
  displayList.reset();
  tgfxWindow.reset();
  lastDrawIndex = -1;
  lastSurfaceWidth = lastSurfaceHeight = 0;
}

void TGFXWindow::destroy(bool postQuit) {
  auto handle = windowHandle;
  if (handle == nullptr) {
    return;
  }
  assert(GetWindowThreadProcessId(handle, nullptr) == GetCurrentThreadId());
  SetWindowLongPtr(handle, GWLP_USERDATA, 0);
  if (!postQuit) {
    // Reopening or leaving the message loop. Still count this HWND until WM_DESTROY.
    SetWindowLongPtr(handle, 0, -1);
  }
  windowHandle = nullptr;
  auto owner = std::move(nativeOwner);
  ShowWindow(handle, SW_HIDE);
  releaseRenderResources();
  // Vulkan may still own the handle until the retired swapchain and surface have been destroyed.
}

}  // namespace hello2d
