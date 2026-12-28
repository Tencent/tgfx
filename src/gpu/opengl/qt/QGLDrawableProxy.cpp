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

#include "QGLDrawableProxy.h"
#include "gpu/resources/DepthStencilTextureView.h"
#include "tgfx/gpu/opengl/qt/QGLWindow.h"

namespace tgfx {
QGLDrawableProxy::QGLDrawableProxy(Context* context, int width, int height, PixelFormat format,
                                   int sampleCount, ImageOrigin origin, QGLWindow* window)
    : _context(context), _width(width), _height(height), _format(format), _sampleCount(sampleCount),
      _origin(origin), _window(window) {
}

QGLDrawableProxy::~QGLDrawableProxy() {
  releaseTexture();
}

void QGLDrawableProxy::onPresentFrame(Context*) {
  // Keep the window alive while presenting; drop the presentation once it is gone.
  auto window = _presentingWindow.lock();
  if (window == nullptr || _window == nullptr) {
    return;
  }
  _window->presentProxy(this);
}

void QGLDrawableProxy::onDiscardFrame(Context*) {
  // A discarded batch still holds the texture slot acquired while rendering, and only the window
  // can return it to the pool.
  releaseTexture();
}

Context* QGLDrawableProxy::getContext() const {
  return _context;
}

int QGLDrawableProxy::width() const {
  return _width;
}

int QGLDrawableProxy::height() const {
  return _height;
}

PixelFormat QGLDrawableProxy::format() const {
  return _format;
}

int QGLDrawableProxy::sampleCount() const {
  return _sampleCount;
}

ImageOrigin QGLDrawableProxy::origin() const {
  return _origin;
}

bool QGLDrawableProxy::externallyOwned() const {
  return false;
}

void QGLDrawableProxy::ensureTextureRTProxy() const {
  if (textureRTProxy == nullptr) {
    // Keep the window alive while resolving; its texture slots dangle once it is gone.
    auto window = _presentingWindow.lock();
    if (window == nullptr || _window == nullptr) {
      return;
    }
    textureRTProxy = _window->acquireTexture(_context, _width, _height);
  }
}

std::shared_ptr<TextureView> QGLDrawableProxy::getTextureView() const {
  return textureRTProxy ? textureRTProxy->getTextureView() : nullptr;
}

std::shared_ptr<TextureProxy> QGLDrawableProxy::asTextureProxy() const {
  return textureRTProxy ? textureRTProxy->asTextureProxy() : nullptr;
}

std::shared_ptr<RenderTarget> QGLDrawableProxy::getRenderTarget() const {
  ensureTextureRTProxy();
  return textureRTProxy ? textureRTProxy->getRenderTarget() : nullptr;
}

std::shared_ptr<DepthStencilTextureView> QGLDrawableProxy::getStencil(int sampleCount) {
  ensureTextureRTProxy();
  return textureRTProxy ? textureRTProxy->getStencil(sampleCount) : nullptr;
}

std::shared_ptr<RenderTargetProxy> QGLDrawableProxy::getTextureTargetProxy() const {
  return textureRTProxy;
}

void QGLDrawableProxy::releaseTexture() {
  if (textureRTProxy != nullptr) {
    // Return the slot only while the window is alive.
    auto window = _presentingWindow.lock();
    if (window != nullptr && _window != nullptr) {
      _window->reuseTexture(textureRTProxy);
    }
    textureRTProxy = nullptr;
  }
}
}  // namespace tgfx
