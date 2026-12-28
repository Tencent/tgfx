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

#include <webgpu/webgpu.h>
#include "tgfx/gpu/Window.h"
#include "tgfx/gpu/webgpu/WebGPUDevice.h"

namespace tgfx {

class WebGPUWindow : public Window {
 public:
  /**
   * Creates a window for a canvas selected from the document. The selected canvas is bound for the
   * lifetime of the window, so replacing or removing the element afterwards does not affect
   * rendering. An empty canvas is allowed; rendering starts once it has a positive size.
   * @param canvasSelector CSS selector for the canvas.
   * @param device Device to render with; defaults to the WebGPU default device.
   * @param colorSpace Optional drawing-buffer color space; defaults to sRGB.
   * Web builds require the WebGPU runtime method for color-space configuration and video uploads.
   * Presentation is synchronized to the display refresh rate.
   */
  static std::shared_ptr<WebGPUWindow> MakeFrom(const std::string& canvasSelector,
                                                std::shared_ptr<WebGPUDevice> device = nullptr,
                                                std::shared_ptr<ColorSpace> colorSpace = nullptr);

  /**
   * Creates a window for a canvas held by the calling thread. The window must be used on that
   * thread, and the canvas must outlive it. tgfx presents every submitted frame, which needs the
   * thread to yield to its event loop. An empty canvas is allowed; rendering starts once it has a
   * positive size. Returns nullptr if creation fails. Web builds require the WebGPU runtime method;
   * see README.md.
   * @param canvas HTMLCanvasElement or OffscreenCanvas.
   * @param device Device to render with; required on threads without a default device.
   * @param colorSpace Optional drawing-buffer color space; defaults to sRGB.
   */
  static std::shared_ptr<WebGPUWindow> MakeFrom(emscripten::val canvas,
                                                std::shared_ptr<WebGPUDevice> device = nullptr,
                                                std::shared_ptr<ColorSpace> colorSpace = nullptr);

  ~WebGPUWindow() override;

 protected:
  std::shared_ptr<RenderTargetProxy> onCreateRenderTarget(Context* context) override;

 private:
  static std::shared_ptr<WebGPUWindow> MakeFromCanvas(emscripten::val canvas,
                                                      const std::string& canvasSelector,
                                                      std::shared_ptr<WebGPUDevice> device,
                                                      std::shared_ptr<ColorSpace> colorSpace);

  WebGPUWindow(std::shared_ptr<Device> device, void* surface, int width, int height,
               std::shared_ptr<ColorSpace> colorSpace);

  // Configures the surface to the current dimensions and applies the color space. Only called with
  // positive dimensions.
  void configureSurface();

  // Configures the canvas's WebGPU context to use the target color space. Must be called after
  // each wgpuSurfaceConfigure() call, since the emscripten surface configuration does not carry
  // the color space information.
  void configureColorSpace(WGPUTextureFormat format, WGPUTextureUsageFlags usage,
                           WGPUCompositeAlphaMode alphaMode);

  // Always set: the actual canvas this window renders to. Resolved once at creation so later DOM
  // changes cannot redirect size queries or color-space configuration.
  emscripten::val _canvas;
  void* _surface = nullptr;
  WGPUTextureFormat _format = WGPUTextureFormat_BGRA8Unorm;
  int _width = 0;
  int _height = 0;
  int _configuredWidth = 0;
  int _configuredHeight = 0;
};

}  // namespace tgfx
