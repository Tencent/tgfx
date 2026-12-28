/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2023 Tencent. All rights reserved.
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

#include "tgfx/gpu/opengl/qt/QGLWindow.h"
#include <QApplication>
#include <QColorSpace>
#include <QQuickWindow>
#include <QThread>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>
#include "QGLDrawableProxy.h"
#include "core/utils/ColorSpaceHelper.h"
#include "core/utils/Log.h"
#include "gpu/proxies/RenderTargetProxy.h"

namespace tgfx {
namespace {
// A queued creation can be cancelled before it runs, including during application shutdown.
struct PendingContext {
  QOpenGLContext* context = new QOpenGLContext();

  ~PendingContext() {
    if (context) {
      context->deleteLater();
    }
  }
};

void DeleteSceneTexture(QSGTexture* texture) {
  if (!texture) {
    return;
  }
  if (texture->thread() == QThread::currentThread()) {
    delete texture;
  } else {
    texture->deleteLater();
  }
}
}  // namespace

std::shared_ptr<QGLWindow> QGLWindow::MakeFrom(QQuickItem* quickItem, bool singleBufferMode,
                                               std::shared_ptr<ColorSpace> colorSpace) {
  if (quickItem == nullptr) {
    return nullptr;
  }
  auto window =
      std::shared_ptr<QGLWindow>(new QGLWindow(quickItem, singleBufferMode, std::move(colorSpace)));
  window->weakThis = window;
  // Read the item and install its connections on its own thread. Qt cancels the invocation
  // if the item is destroyed before dispatch.
  QMetaObject::invokeMethod(
      quickItem,
      [weak = window->weakThis] {
        if (auto current = weak.lock()) {
          current->initDevice();
        }
      },
      Qt::AutoConnection);
  return window;
}

QGLWindow::QGLWindow(QQuickItem* quickItem, bool singleBufferMode,
                     std::shared_ptr<ColorSpace> colorSpace)
    : quickItem(quickItem), maxTextureCount(singleBufferMode ? 1 : 2) {
  _colorSpace = std::move(colorSpace);
  auto app = QApplication::instance();
  if (app != nullptr && QThread::currentThread() != app->thread()) {
    renderThread = QThread::currentThread();
  }
}

QGLWindow::~QGLWindow() {
  QObject::disconnect(itemConnection);
  QObject::disconnect(destroyConnection);
  QObject::disconnect(syncConnection);
  QObject::disconnect(renderConnection);
  QObject::disconnect(invalidateConnection);
}

void QGLWindow::moveToThread(QThread* thread) {
  std::shared_ptr<Device> device;
  {
    std::lock_guard<std::mutex> lock(locker);
    renderThread = thread;
    device = _device;
  }
  if (device) {
    static_cast<QGLDevice*>(device.get())->moveToThread(thread);
  }
}

QSGTexture* QGLWindow::getQSGTexture() {
  std::shared_ptr<RenderTargetProxy> localProxy = nullptr;
  uint64_t generation = 0;
  {
    std::lock_guard<std::mutex> autoLock(locker);
    generation = deviceGeneration;
    localProxy = std::move(pendingProxy);
  }
  if (localProxy != nullptr) {
    auto textureView = localProxy->getTextureView();
    GLTextureInfo info = {};
    if (textureView != nullptr && textureView->getBackendTexture().getGLTextureInfo(&info)) {
      QPointer<QQuickWindow> nativeWindow;
      {
        std::lock_guard<std::mutex> autoLock(locker);
        if (generation == deviceGeneration) {
          nativeWindow = attachedWindow;
        }
      }
      QSGTexture* texture = nullptr;
      if (nativeWindow != nullptr) {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        texture = QNativeInterface::QSGOpenGLTexture::fromNative(
            info.id, nativeWindow, QSize(localProxy->width(), localProxy->height()),
            QQuickWindow::TextureHasAlphaChannel);
#elif (QT_VERSION >= QT_VERSION_CHECK(5, 15, 0))
        texture = nativeWindow->createTextureFromNativeObject(
            QQuickWindow::NativeObjectTexture, &info.id, 0,
            QSize(localProxy->width(), localProxy->height()), QQuickWindow::TextureHasAlphaChannel);
#else
        texture = nativeWindow->createTextureFromId(
            info.id, QSize(localProxy->width(), localProxy->height()),
            QQuickWindow::TextureHasAlphaChannel);
#endif
      }
      // Texture destruction can emit QObject::destroyed and reenter the window.
      std::shared_ptr<QSGTexture> replacement(texture, DeleteSceneTexture);
      std::lock_guard<std::mutex> autoLock(locker);
      if (generation == deviceGeneration && texture != nullptr) {
        presentedQSGTexture.swap(replacement);
        if (maxTextureCount > 1) {
          // The scene graph is still sampling this texture until a later synchronization
          // replaces it. Only return the previous front buffer to the worker.
          presentedProxy.swap(localProxy);
        }
      }
    }
    if (localProxy) {
      reuseTexture(localProxy);
    }
  }
  std::lock_guard<std::mutex> autoLock(locker);
  if (generation != deviceGeneration) {
    return nullptr;
  }
  return presentedQSGTexture.get();
}

std::shared_ptr<RenderTargetProxy> QGLWindow::onCreateRenderTarget(Context* context) {
  int width = 0;
  int height = 0;
  {
    std::lock_guard<std::mutex> lock(locker);
    if (!context || _device.get() != context->device() || !attachedWindow) {
      return nullptr;
    }
    width = pixelWidth;
    height = pixelHeight;
  }
  if (width <= 0 || height <= 0) {
    return nullptr;
  }
  return std::make_shared<QGLDrawableProxy>(context, width, height, PixelFormat::RGBA_8888, 1,
                                            ImageOrigin::TopLeft, this);
}

void QGLWindow::presentProxy(QGLDrawableProxy* proxy) {
  if (proxy == nullptr) {
    return;
  }
  if (proxy->getTextureView() == nullptr) {
    proxy->releaseTexture();
    return;
  }
  auto targetProxy = proxy->takeTextureTargetProxy();
  if (targetProxy == nullptr) {
    return;
  }
  std::shared_ptr<RenderTargetProxy> oldProxy = nullptr;
  {
    std::lock_guard<std::mutex> autoLock(locker);
    if (_device.get() != proxy->getContext()->device()) {
      return;
    }
    oldProxy = std::move(pendingProxy);
    pendingProxy = std::move(targetProxy);
  }
  // Release the proxy from the previous pending frame if it was not consumed.
  if (oldProxy != nullptr) {
    reuseTexture(oldProxy);
  }
  requestUpdate();
}

std::shared_ptr<RenderTargetProxy> QGLWindow::acquireTexture(Context* context, int width,
                                                             int height) {
  std::shared_ptr<RenderTargetProxy> result = nullptr;
  std::shared_ptr<RenderTargetProxy> discardedPending = nullptr;
  std::vector<std::shared_ptr<RenderTargetProxy>> removedProxies = {};
  {
    std::lock_guard<std::mutex> autoLock(locker);
    if (_device.get() != context->device()) {
      return nullptr;
    }
    // A newer frame can replace an unconsumed frame, never the texture being displayed.
    if (pendingProxy && (maxTextureCount == 1 || presentedProxy)) {
      for (auto& slot : textureSlots) {
        if (slot.proxy == pendingProxy) {
          slot.available = true;
          break;
        }
      }
      discardedPending = std::move(pendingProxy);
      pendingProxy = nullptr;
    }
    // Find an available slot with matching size, and remove stale slots with mismatched size.
    auto it = textureSlots.begin();
    while (it != textureSlots.end()) {
      if (!it->available) {
        ++it;
        continue;
      }
      if (it->proxy->width() == width && it->proxy->height() == height) {
        it->available = false;
        result = it->proxy;
        break;
      }
      removedProxies.push_back(std::move(it->proxy));
      it = textureSlots.erase(it);
    }
    if (result == nullptr) {
      if (static_cast<int>(textureSlots.size()) >= maxTextureCount) {
        LOGE(
            "QGLWindow::acquireTexture() All textures are in use. No available texture in the "
            "pool.");
        return nullptr;
      }
      auto proxy = RenderTargetProxy::Make(context, width, height, false);
      if (proxy == nullptr) {
        return nullptr;
      }
      textureSlots.push_back({proxy, false});
      result = proxy;
    }
  }
  return result;
}

void QGLWindow::reuseTexture(const std::shared_ptr<RenderTargetProxy>& proxy) {
  std::lock_guard<std::mutex> autoLock(locker);
  for (auto& slot : textureSlots) {
    if (slot.proxy == proxy) {
      slot.available = true;
      return;
    }
  }
}

void QGLWindow::initDevice() {
  auto nativeWindow = quickItem->window();
  if (nativeWindow != nullptr) {
    auto icc = nativeWindow->format().colorSpace().iccProfile();
    std::shared_ptr<ColorSpace> currentColorSpace =
        ColorSpace::MakeFromICC(icc.data(), static_cast<size_t>(icc.size()));
    if (_colorSpace != nullptr && !NearlyEqual(currentColorSpace.get(), _colorSpace.get())) {
      LOGE(
          "QGLWindow::MakeFrom() The specified ColorSpace does not match the window's ColorSpace. "
          "Rendering may have color inaccuracies.");
    }
  }
  auto weak = weakThis;
  itemConnection = QObject::connect(quickItem.data(), &QQuickItem::windowChanged,
                                    [weak](QQuickWindow* nativeWindow) {
                                      if (auto window = weak.lock()) {
                                        window->attachWindow(nativeWindow);
                                      }
                                    });
  destroyConnection = QObject::connect(quickItem.data(), &QObject::destroyed, [weak] {
    if (auto window = weak.lock()) {
      window->attachWindow(nullptr);
    }
  });
  attachWindow(nativeWindow);
}

void QGLWindow::attachWindow(QQuickWindow* nativeWindow) {
  QObject::disconnect(syncConnection);
  QObject::disconnect(renderConnection);
  QObject::disconnect(invalidateConnection);
  uint64_t generation;
  {
    std::lock_guard<std::mutex> lock(locker);
    attachedWindow = nativeWindow;
    generation = ++deviceGeneration;
  }
  resetDeviceState(generation);
  if (!nativeWindow) {
    return;
  }
  auto weak = weakThis;
  // Qt blocks the GUI thread during synchronization. Snapshot item geometry here so a worker
  // creating a Surface never dereferences a QQuickItem while the GUI thread destroys it.
  syncConnection = QObject::connect(
      nativeWindow, &QQuickWindow::beforeSynchronizing, nativeWindow,
      [weak, nativeWindow] {
        if (auto window = weak.lock()) {
          std::lock_guard<std::mutex> lock(window->locker);
          if (window->attachedWindow == nativeWindow && window->quickItem) {
            if (window->maxTextureCount == 1) {
              window->renderThread = QThread::currentThread();
            }
            auto ratio = nativeWindow->effectiveDevicePixelRatio();
            window->pixelWidth = static_cast<int>(ceil(window->quickItem->width() * ratio));
            window->pixelHeight = static_cast<int>(ceil(window->quickItem->height() * ratio));
          }
        }
      },
      Qt::DirectConnection);
  renderConnection = QObject::connect(
      nativeWindow, &QQuickWindow::beforeRendering, nativeWindow,
      [weak, nativeWindow] {
        if (auto window = weak.lock()) {
          window->prepareDevice(nativeWindow);
        }
      },
      Qt::DirectConnection);
  invalidateConnection = QObject::connect(
      nativeWindow, &QQuickWindow::sceneGraphInvalidated, nativeWindow,
      [weak, nativeWindow] {
        if (auto window = weak.lock()) {
          uint64_t current;
          {
            std::lock_guard<std::mutex> lock(window->locker);
            if (window->attachedWindow != nativeWindow) {
              return;
            }
            current = ++window->deviceGeneration;
          }
          window->resetDeviceState(current);
        }
      },
      Qt::DirectConnection);
  requestUpdate();
}

void QGLWindow::prepareDevice(QQuickWindow* nativeWindow) {
  auto app = QApplication::instance();
  auto shareContext = QOpenGLContext::currentContext();
  if (!app || !shareContext || !shareContext->isValid()) {
    return;
  }
  uint64_t generation;
  {
    std::lock_guard<std::mutex> lock(locker);
    if (attachedWindow != nativeWindow || creatingDevice || _device) {
      return;
    }
    generation = deviceGeneration;
    creatingDevice = true;
  }
  // Share on the scene graph thread, then create the offscreen surface on the GUI thread.
  auto pending = std::make_shared<PendingContext>();
  pending->context->setFormat(shareContext->format());
  pending->context->setShareContext(shareContext);
  if (pending->context->create()) {
    pending->context->moveToThread(app->thread());
    auto weak = weakThis;
    if (QMetaObject::invokeMethod(
            app,
            [weak, pending, generation] {
              if (auto window = weak.lock()) {
                window->createDevice(std::exchange(pending->context, nullptr), generation);
              }
            },
            Qt::AutoConnection)) {
      return;
    }
  }
  std::lock_guard<std::mutex> lock(locker);
  if (deviceGeneration == generation) {
    creatingDevice = false;
  }
}

bool QGLWindow::createDevice(QOpenGLContext* context, uint64_t generation) {
  if (context == nullptr) {
    return false;
  }
  std::unique_ptr<QOpenGLContext> pending(context);
  {
    std::lock_guard<std::mutex> lock(locker);
    if (generation != deviceGeneration) {
      return false;
    }
  }
  // Qt can dispatch events during platform surface creation. Recheck the generation before
  // publishing the new device, without holding the window lock across Qt calls.
  std::shared_ptr<QGLDevice> device;
  if (QApplication::instance() && context->isValid()) {
    auto surface = std::make_unique<QOffscreenSurface>();
    surface->setFormat(context->format());
    surface->create();
    if (surface->isValid()) {
      device = QGLDevice::MakeFrom(context, surface.get(), true);
      if (device) {
        pending.release();
        surface.release();
      }
    }
  }
  QPointer<QThread> target;
  {
    std::lock_guard<std::mutex> lock(locker);
    if (generation != deviceGeneration) {
      return false;
    }
    if (!device) {
      creatingDevice = false;
      return false;
    }
    target = renderThread;
  }
  if (target) {
    device->moveToThread(target);
  }
  {
    std::lock_guard<std::mutex> lock(locker);
    if (generation != deviceGeneration) {
      return false;
    }
    creatingDevice = false;
    _device = std::move(device);
  }
  requestUpdate();
  return true;
}

void QGLWindow::resetDeviceState(uint64_t generation) {
  std::shared_ptr<Device> oldDevice = nullptr;
  std::vector<TextureSlot> oldSlots = {};
  std::shared_ptr<RenderTargetProxy> oldPending = nullptr;
  std::shared_ptr<RenderTargetProxy> oldPresented;
  std::shared_ptr<QSGTexture> oldTexture;
  {
    std::lock_guard<std::mutex> autoLock(locker);
    if (generation < deviceGeneration) {
      return;
    }
    deviceGeneration = generation;
    pixelWidth = pixelHeight = 0;
    creatingDevice = false;
    oldDevice = std::move(_device);
    _device = nullptr;
    oldSlots = std::move(textureSlots);
    textureSlots.clear();
    oldPending = std::move(pendingProxy);
    pendingProxy = nullptr;
    oldPresented = std::move(presentedProxy);
    oldTexture = std::move(presentedQSGTexture);
  }
}

void QGLWindow::requestUpdate() {
  QPointer<QQuickItem> item = nullptr;
  {
    std::lock_guard<std::mutex> autoLock(locker);
    item = quickItem;
  }
  if (item == nullptr) {
    return;
  }
  auto app = QApplication::instance();
  if (app) {
    QMetaObject::invokeMethod(
        app,
        [item] {
          if (item) {
            item->update();
          }
        },
        Qt::QueuedConnection);
  }
}
}  // namespace tgfx
