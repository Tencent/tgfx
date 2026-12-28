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

#if defined(TGFX_USE_QT)

#include <QCoreApplication>
#include <QEvent>
#include <QOffscreenSurface>
#include <QQuickItem>
#include <QQuickWindow>
#include <cmath>
#include <memory>
#include <thread>
#include "gpu/opengl/qt/QGLDrawableProxy.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/opengl/qt/QGLWindow.h"
#include "utils/TestUtils.h"

namespace tgfx {

#ifdef TGFX_TEST_ACCESS_PRIVATE

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, QueuedInitializationDoesNotKeepWindowAlive) {
  QQuickItem item;
  std::shared_ptr<QGLWindow> window;
  std::thread worker([&] { window = QGLWindow::MakeFrom(&item); });
  worker.join();
  ASSERT_NE(window, nullptr);
  EXPECT_EQ(window->deviceCreator, nullptr);
  std::weak_ptr<QGLWindow> weak = window;
  window.reset();
  EXPECT_TRUE(weak.expired());
  QCoreApplication::sendPostedEvents(&item, QEvent::MetaCall);
}

TGFX_TEST(QGLWindowLifetimeTest, MakeFromAcceptsItemWithoutAssociatedWindow) {
  EXPECT_EQ(QGLWindow::MakeFrom(nullptr), nullptr);
  QQuickWindow native;
  QQuickItem item;
  auto window = QGLWindow::MakeFrom(&item);
  ASSERT_NE(window, nullptr);
  EXPECT_EQ(window->getDevice(), nullptr);
  item.setParentItem(native.contentItem());
  ContextScope scope;
  ASSERT_NE(scope.getContext(), nullptr);
  ASSERT_TRUE(QMetaObject::invokeMethod(&native, "beforeRendering", Qt::DirectConnection));
  auto device = window->getDevice();
  ASSERT_NE(device, nullptr);
  item.setSize(QSizeF(32, 16));
  ASSERT_TRUE(QMetaObject::invokeMethod(&native, "beforeSynchronizing", Qt::DirectConnection));
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  auto surface = Surface::MakeFrom(context, window);
  device->unlock();
  ASSERT_NE(surface, nullptr);
  EXPECT_EQ(surface->width(), static_cast<int>(std::ceil(32 * native.devicePixelRatio())));
  surface.reset();
  item.setParentItem(nullptr);
  EXPECT_EQ(window->getDevice(), nullptr);
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, SceneTextureReleasedOutsideWindowLock) {
  struct Texture : QSGTexture {
    qint64 comparisonKey() const override {
      return 0;
    }
    QSize textureSize() const override {
      return {};
    }
    bool hasAlphaChannel() const override {
      return false;
    }
    bool hasMipmaps() const override {
      return false;
    }
  };
  QQuickItem item;
  auto window = QGLWindow::MakeFrom(&item);
  auto texture = new Texture();
  window->presentedQSGTexture = texture;
  bool released = false;
  QObject::connect(texture, &QObject::destroyed, [&] {
    released = true;
    std::thread probe([&] {
      std::unique_lock<std::mutex> lock(window->locker, std::try_to_lock);
      EXPECT_TRUE(lock.owns_lock());
    });
    probe.join();
  });
  window->resetDevice();
  EXPECT_TRUE(released);
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, ItemCanBeDestroyedBeforeWindow) {
  auto item = std::make_unique<QQuickItem>();
  auto window = QGLWindow::MakeFrom(item.get(), false);
  ASSERT_NE(window, nullptr);
  item.reset();
  EXPECT_TRUE(window->quickItem.isNull());
  window.reset();
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, QueuedCreationAfterWindowChangeIsRejected) {
  QQuickWindow first;
  QQuickWindow second;
  QQuickItem item;
  item.setParentItem(first.contentItem());
  auto window = QGLWindow::MakeFrom(&item);
  ASSERT_NE(window, nullptr);
  QOffscreenSurface surface;
  surface.create();
  ASSERT_TRUE(surface.isValid());
  std::thread worker([&] {
    QOpenGLContext context;
    context.setFormat(surface.format());
    ASSERT_TRUE(context.create());
    ASSERT_TRUE(context.makeCurrent(&surface));
    ASSERT_TRUE(QMetaObject::invokeMethod(&first, "beforeRendering", Qt::DirectConnection));
    context.doneCurrent();
  });
  worker.join();
  auto pending = window->pendingContext;
  ASSERT_NE(pending, nullptr);
  item.setParentItem(second.contentItem());
  QCoreApplication::sendPostedEvents(QCoreApplication::instance(), QEvent::MetaCall);
  EXPECT_TRUE(pending.isNull());
  EXPECT_EQ(window->getDevice(), nullptr);
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, SceneGraphInvalidationResetsWindowState) {
  QQuickWindow first;
  QQuickWindow second;
  QQuickItem item;
  item.setParentItem(first.contentItem());
  auto window = QGLWindow::MakeFrom(&item);
  item.setParentItem(second.contentItem());
  auto device = DevicePool::Make();
  ASSERT_NE(device, nullptr);
  window->_device = device;
  ASSERT_TRUE(QMetaObject::invokeMethod(&first, "sceneGraphInvalidated", Qt::DirectConnection));
  EXPECT_EQ(window->getDevice(), device);
  ASSERT_TRUE(QMetaObject::invokeMethod(&second, "sceneGraphInvalidated", Qt::DirectConnection));
  EXPECT_EQ(window->getDevice(), nullptr);
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, DrawableProxyReturnsTextureSlotWhenDestroyed) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "OpenGL backend not available";
  }
  auto window = std::shared_ptr<QGLWindow>(new QGLWindow(nullptr, false));
  window->weakThis = window;
  window->_device = DevicePool::Make();
  auto proxy = std::make_shared<QGLDrawableProxy>(context, 16, 16, PixelFormat::RGBA_8888, 1,
                                                  ImageOrigin::TopLeft, window.get());
  proxy->setPresentingWindow(window);
  ASSERT_NE(proxy->getRenderTarget(), nullptr);
  ASSERT_EQ(window->textureSlots.size(), 1u);
  EXPECT_FALSE(window->textureSlots[0].available);
  proxy.reset();
  ASSERT_EQ(window->textureSlots.size(), 1u);
  EXPECT_TRUE(window->textureSlots[0].available);
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, DrawableProxySurvivesWindowDestruction) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "OpenGL backend not available";
  }
  std::shared_ptr<QGLDrawableProxy> proxy = nullptr;
  {
    auto window = std::shared_ptr<QGLWindow>(new QGLWindow(nullptr, false));
    window->weakThis = window;
    window->_device = DevicePool::Make();
    proxy = std::make_shared<QGLDrawableProxy>(context, 16, 16, PixelFormat::RGBA_8888, 1,
                                               ImageOrigin::TopLeft, window.get());
    proxy->setPresentingWindow(window);
    ASSERT_NE(proxy->getRenderTarget(), nullptr);
  }
  proxy->onDiscardFrame(nullptr);
  proxy->onPresentFrame(nullptr);
  proxy.reset();
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, ResetDoesNotReleaseSharedDevice) {
  auto device = DevicePool::Make();
  ASSERT_NE(device, nullptr);
  auto first = std::shared_ptr<QGLWindow>(new QGLWindow(nullptr, false));
  first->weakThis = first;
  auto second = std::shared_ptr<QGLWindow>(new QGLWindow(nullptr, false));
  second->weakThis = second;
  first->_device = device;
  second->_device = device;
  first->resetDevice();
  EXPECT_TRUE(first->_device == nullptr);
  EXPECT_EQ(second->_device, device);
  auto context = device->lockContext();
  ASSERT_NE(context, nullptr);
  device->unlock();
}

#endif

}  // namespace tgfx

#endif
