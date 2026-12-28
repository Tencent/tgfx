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

#pragma once

#ifndef UNICODE
#define UNICODE
#endif

#include <Windows.h>
#include <Windowsx.h>
#include <Winuser.h>
#include <functional>
#include <memory>
#include <string>
#include "hello2d/AppHost.h"
#include "hello2d/LayerBuilder.h"
#include "tgfx/core/Point.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/vulkan/VulkanDevice.h"
#include "tgfx/gpu/vulkan/VulkanWindow.h"
#include "tgfx/layers/DisplayList.h"

namespace hello2d {
struct NativeWindowOwner;

// Owned by the UI thread in wWinMain. Other threads can post WM_CLOSE to the HWND.
class TGFXWindow {
 public:
  TGFXWindow();
  virtual ~TGFXWindow();

  bool open();

 private:
  HWND windowHandle = nullptr;
  bool painting = false;
  bool closePending = false;
  std::shared_ptr<NativeWindowOwner> nativeOwner = nullptr;
  int currentDrawerIndex = 0;
  int lastDrawIndex = -1;
  double lastZoomArgument = 0.0;
  float zoomScale = 1.0f;
  tgfx::Point contentOffset = {0.0f, 0.0f};
  std::shared_ptr<tgfx::VulkanWindow> tgfxWindow = nullptr;
  std::shared_ptr<tgfx::Surface> surface = nullptr;
  std::shared_ptr<hello2d::AppHost> appHost = nullptr;
  std::unique_ptr<tgfx::DisplayList> displayList = nullptr;
  std::shared_ptr<tgfx::Layer> contentLayer = nullptr;
  int lastSurfaceWidth = 0;
  int lastSurfaceHeight = 0;

  static WNDCLASS RegisterWindowClass();
  static LRESULT CALLBACK WndProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept;

  LRESULT handleMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam) noexcept;

  void destroy(bool postQuit);
  void releaseRenderResources();
  void centerAndShow();
  float getPixelRatio();
  void createAppHost();
  void createDisplayList();
  void updateLayerTree();
  void updateZoomScaleAndOffset();
  void applyCenteringTransform();
  void draw();

  bool isDrawing = true;
};
}  // namespace hello2d
