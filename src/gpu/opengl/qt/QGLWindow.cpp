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
#include <utility>
#include "QGLDrawableProxy.h"
#include "core/utils/ColorSpaceHelper.h"
#include "core/utils/Log.h"
#include "gpu/proxies/RenderTargetProxy.h"

namespace tgfx {
class QGLDeviceCreator : public QObject {
  Q_OBJECT
 public:
  QGLDeviceCreator(QQuickItem* item, QGLWindow* window) : item(item), window(window->weakThis) {
    connect(item, &QQuickItem::windowChanged, this, &QGLDeviceCreator::handleWindowChanged);
    connect(item, &QObject::destroyed, this, [this] { handleWindowChanged(nullptr); });
    if (item->window()) {
      handleWindowChanged(item->window());
    }
  }

 private:
  QPointer<QQuickItem> item;
  std::weak_ptr<QGLWindow> window;
  QPointer<QQuickWindow> attachedWindow;

  Q_SLOT
  void handleWindowChanged(QQuickWindow* nativeWindow) {
    if (attachedWindow) {
      disconnect(attachedWindow, nullptr, this, nullptr);
    }
    attachedWindow = nativeWindow;
    auto self = window.lock();
    if (!self) {
      return;
    }
    self->resetDevice();
    if (nativeWindow != nullptr) {
      // Only read item geometry on the GUI thread or while Qt blocks it during synchronization.
      auto syncSize = [weak = window, item = item, nativeWindow] {
        auto current = weak.lock();
        if (current && item && item->window() == nativeWindow) {
          auto ratio = nativeWindow->devicePixelRatio();
          auto size = QSize(static_cast<int>(ceil(item->width() * ratio)),
                            static_cast<int>(ceil(item->height() * ratio)));
          std::lock_guard<std::mutex> lock(current->locker);
          current->pixelSize = size;
        }
      };
      syncSize();
      connect(nativeWindow, &QQuickWindow::beforeSynchronizing, this, syncSize,
              Qt::DirectConnection);
      connect(
          nativeWindow, &QQuickWindow::sceneGraphInvalidated, this,
          [weak = window] {
            if (auto current = weak.lock()) {
              current->resetDevice();
            }
          },
          Qt::DirectConnection);
      auto shareContext = getShareContext(nativeWindow);
      if (shareContext && shareContext->thread() == QThread::currentThread()) {
        // We are on the same thread as the QSG render thread, so we can create the device here.
        createDevice(shareContext);
      }
      // Also handle scene graph recreation on the same window.
      connect(nativeWindow, &QQuickWindow::beforeRendering, this,
              &QGLDeviceCreator::onBeforeRendering, Qt::DirectConnection);
      item->update();
    }
  }

  Q_SLOT
  void onBeforeRendering() {
    createDevice(QOpenGLContext::currentContext());
  }

  QOpenGLContext* getShareContext(QQuickWindow* nativeWindow) {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    return reinterpret_cast<QOpenGLContext*>(nativeWindow->rendererInterface()->getResource(
        nativeWindow, QSGRendererInterface::OpenGLContextResource));
#else
    return nativeWindow->openglContext();
#endif
  }

  void createDevice(QOpenGLContext* shareContext) {
    // Creating a context that shares with a context that is current on another thread is not safe,
    // some drivers on windows can reject this. So we have to create the context here on the QSG
    // render thread.
    auto self = window.lock();
    auto app = QApplication::instance();
    if (!self || !shareContext || !app) {
      return;
    }
    std::unique_ptr<QOpenGLContext> context;
    {
      std::lock_guard<std::mutex> lock(self->locker);
      if (self->_device || self->pendingContext) {
        return;
      }
      context = std::make_unique<QOpenGLContext>();
      self->pendingContext = context.get();
      if (self->maxTextureCount == 1) {
        self->renderThread = QThread::currentThread();
      }
    }
    context->setFormat(shareContext->format());
    context->setShareContext(shareContext);
    if (!context->create()) {
      return;
    }
    context->moveToThread(app->thread());
    // The queued call owns the context until adoption. Never keep the window or item alive.
    QMetaObject::invokeMethod(
        app,
        [weak = window, context = std::move(context)]() mutable {
          if (auto current = weak.lock()) {
            current->createDevice(std::move(context));
          }
        },
        Qt::AutoConnection);
  }
};

std::shared_ptr<QGLWindow> QGLWindow::MakeFrom(QQuickItem* quickItem, bool singleBufferMode,
                                               std::shared_ptr<ColorSpace> colorSpace) {
  if (quickItem == nullptr) {
    return nullptr;
  }
  auto window =
      std::shared_ptr<QGLWindow>(new QGLWindow(quickItem, singleBufferMode, std::move(colorSpace)));
  window->weakThis = window;
  QMetaObject::invokeMethod(
      quickItem,
      [weak = window->weakThis] {
        if (auto self = weak.lock()) {
          self->initDevice();
        }
      },
      Qt::AutoConnection);
  return window;
}

QGLWindow::QGLWindow(QQuickItem* quickItem, bool singleBufferMode,
                     std::shared_ptr<ColorSpace> colorSpace)
    : quickItem(quickItem), maxTextureCount(singleBufferMode ? 1 : 2) {
  _colorSpace = std::move(colorSpace);
  if (quickItem && QThread::currentThread() != quickItem->thread()) {
    renderThread = QThread::currentThread();
  }
}

QGLWindow::~QGLWindow() {
  if (deviceCreator) {
    deviceCreator->deleteLater();
  }
  resetDevice();
}

void QGLWindow::moveToThread(QThread* thread) {
  std::lock_guard<std::mutex> autoLock(locker);
  renderThread = thread;
  if (_device != nullptr) {
    static_cast<QGLDevice*>(_device.get())->moveToThread(renderThread);
  }
}

QSGTexture* QGLWindow::getQSGTexture() {
  std::shared_ptr<RenderTargetProxy> localProxy = nullptr;
  {
    std::lock_guard<std::mutex> autoLock(locker);
    localProxy = std::move(pendingProxy);
  }
  if (localProxy != nullptr) {
    auto textureView = localProxy->getTextureView();
    GLTextureInfo info = {};
    if (textureView != nullptr && textureView->getBackendTexture().getGLTextureInfo(&info)) {
      auto nativeWindow = quickItem ? quickItem->window() : nullptr;
      if (nativeWindow != nullptr) {
        delete std::exchange(presentedQSGTexture, nullptr);
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        presentedQSGTexture = QNativeInterface::QSGOpenGLTexture::fromNative(
            info.id, nativeWindow, QSize(localProxy->width(), localProxy->height()),
            QQuickWindow::TextureHasAlphaChannel);
#elif (QT_VERSION >= QT_VERSION_CHECK(5, 15, 0))
        presentedQSGTexture = nativeWindow->createTextureFromNativeObject(
            QQuickWindow::NativeObjectTexture, &info.id, 0,
            QSize(localProxy->width(), localProxy->height()), QQuickWindow::TextureHasAlphaChannel);
#else
        presentedQSGTexture = nativeWindow->createTextureFromId(
            info.id, QSize(localProxy->width(), localProxy->height()),
            QQuickWindow::TextureHasAlphaChannel);
#endif
      }
    }
    reuseTexture(localProxy);
  }
  return presentedQSGTexture;
}

std::shared_ptr<RenderTargetProxy> QGLWindow::onCreateRenderTarget(Context* context) {
  std::lock_guard<std::mutex> lock(locker);
  if (_device.get() != context->device() || pixelSize.isEmpty()) {
    return nullptr;
  }
  return std::make_shared<QGLDrawableProxy>(context, pixelSize.width(), pixelSize.height(),
                                            PixelFormat::RGBA_8888, 1, ImageOrigin::TopLeft, this);
}

void QGLWindow::presentProxy(QGLDrawableProxy* proxy) {
  if (proxy->getTextureView() == nullptr) {
    proxy->releaseTexture();
    return;
  }
  std::shared_ptr<RenderTargetProxy> oldProxy = nullptr;
  {
    std::lock_guard<std::mutex> autoLock(locker);
    if (_device.get() != proxy->getContext()->device()) {
      return;
    }
    oldProxy = std::move(pendingProxy);
    pendingProxy = proxy->getTextureTargetProxy();
    proxy->textureRTProxy = nullptr;
  }
  // Release the proxy from the previous pending frame if it was not consumed.
  if (oldProxy != nullptr) {
    reuseTexture(oldProxy);
  }
  if (auto app = QApplication::instance()) {
    QMetaObject::invokeMethod(
        app,
        [item = quickItem] {
          if (item) {
            item->update();
          }
        },
        Qt::AutoConnection);
  }
}

std::shared_ptr<RenderTargetProxy> QGLWindow::acquireTexture(Context* context, int width,
                                                             int height) {
  std::lock_guard<std::mutex> autoLock(locker);
  if (_device.get() != context->device()) {
    return nullptr;
  }
  // In single buffer mode, reclaim the pending frame if it hasn't been consumed yet.
  // This handles the case where draw() is called before getQSGTexture() in singleBufferMode.
  // In dual buffer mode, we have 2 slots available, so no need to reclaim the pending proxy.
  if (maxTextureCount == 1 && pendingProxy != nullptr) {
    for (auto& slot : textureSlots) {
      if (slot.proxy == pendingProxy) {
        slot.available = true;
        break;
      }
    }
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
      return it->proxy;
    }
    it = textureSlots.erase(it);
  }
  if (static_cast<int>(textureSlots.size()) >= maxTextureCount) {
    LOGE("QGLWindow::acquireTexture() All textures are in use. No available texture in the pool.");
    return nullptr;
  }
  auto proxy = RenderTargetProxy::Make(context, width, height, false);
  if (proxy == nullptr) {
    return nullptr;
  }
  textureSlots.push_back({proxy, false});
  return proxy;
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
  if (auto nativeWindow = quickItem->window()) {
    auto icc = nativeWindow->format().colorSpace().iccProfile();
    std::shared_ptr<ColorSpace> currentColorSpace =
        ColorSpace::MakeFromICC(icc.data(), static_cast<size_t>(icc.size()));
    if (_colorSpace != nullptr && !NearlyEqual(currentColorSpace.get(), _colorSpace.get())) {
      LOGE(
          "QGLWindow::MakeFrom() The specified ColorSpace does not match the window's ColorSpace. "
          "Rendering may have color inaccuracies.");
    }
  }
  deviceCreator = new QGLDeviceCreator(quickItem, this);
}

void QGLWindow::resetDevice() {
  std::shared_ptr<Device> oldDevice;
  QSGTexture* texture = nullptr;
  {
    std::lock_guard<std::mutex> lock(locker);
    pendingContext = nullptr;
    pixelSize = {};
    oldDevice = std::move(_device);
    pendingProxy.reset();
    textureSlots.clear();
    texture = std::exchange(presentedQSGTexture, nullptr);
  }
  if (texture && texture->thread() != QThread::currentThread()) {
    texture->deleteLater();
  } else {
    delete texture;
  }
}

void QGLWindow::createDevice(std::unique_ptr<QOpenGLContext> pending) {
  auto context = pending.get();
  {
    std::lock_guard<std::mutex> lock(locker);
    if (!quickItem || pendingContext != context) {
      return;
    }
  }
  auto surface = std::make_unique<QOffscreenSurface>();
  surface->setFormat(context->format());
  surface->create();
  auto device = QGLDevice::MakeFrom(context, surface.get(), true);
  if (!device) {
    return;
  }
  pending.release();
  surface.release();
  {
    std::lock_guard<std::mutex> lock(locker);
    if (pendingContext != context) {
      return;
    }
    pendingContext = nullptr;
    if (renderThread != nullptr) {
      device->moveToThread(renderThread);
    }
    _device = std::move(device);
  }
  if (quickItem) {
    quickItem->update();
  }
}
}  // namespace tgfx

#include "QGLWindow.moc"
