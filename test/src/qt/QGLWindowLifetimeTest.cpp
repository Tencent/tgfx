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
#include <QQuickItem>
#include <QQuickWindow>
#include <memory>
#include <thread>
#include "gpu/opengl/qt/QGLDrawableProxy.h"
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
  EXPECT_EQ(window->deviceGeneration, 0u);
  std::weak_ptr<QGLWindow> weak = window;
  window.reset();
  EXPECT_TRUE(weak.expired());
  QCoreApplication::sendPostedEvents(&item, QEvent::MetaCall);
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, DualBufferNeverRecyclesDisplayedTexture) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto window = std::shared_ptr<QGLWindow>(new QGLWindow(nullptr, false));
  window->_device = DevicePool::Make();
  auto front = window->acquireTexture(context, 16, 16);
  ASSERT_NE(front, nullptr);
  window->presentedProxy = front;
  auto pending = window->acquireTexture(context, 16, 16);
  ASSERT_NE(pending, nullptr);
  EXPECT_NE(pending, front);
  window->pendingProxy = pending;
  EXPECT_EQ(window->acquireTexture(context, 16, 16), pending);
  EXPECT_EQ(window->presentedProxy, front);
  window->resetDeviceState(1);
  EXPECT_EQ(window->presentedProxy, nullptr);
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, SceneTextureReleasedOutsideWindowLock) {
  TGFX_PRIVATE_ACCESS({
    QQuickItem item;
    auto window = QGLWindow::MakeFrom(&item);
    ASSERT_NE(window, nullptr);
    bool released = false;
    window->presentedQSGTexture.reset(static_cast<QSGTexture*>(nullptr), [&](QSGTexture*) {
      released = true;
      // Probe from a different thread so even the failing case never recursively locks a mutex.
      std::thread probe([&] {
        std::unique_lock<std::mutex> lock(window->locker, std::try_to_lock);
        EXPECT_TRUE(lock.owns_lock());
      });
      probe.join();
    });
    window->resetDeviceState(window->deviceGeneration + 1);
    EXPECT_TRUE(released);
  });
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, MakeFromAcceptsItemWithoutAssociatedWindow) {
  TGFX_PRIVATE_ACCESS({
    EXPECT_EQ(QGLWindow::MakeFrom(nullptr), nullptr);
    QQuickItem item;
    ASSERT_EQ(item.window(), nullptr);
    auto window = QGLWindow::MakeFrom(&item, true);
    ASSERT_NE(window, nullptr);
    auto generation = window->deviceGeneration;
    EXPECT_GT(generation, 0u);

    auto firstNativeWindow = std::make_unique<QQuickWindow>();
    item.setParentItem(firstNativeWindow->contentItem());
    ASSERT_EQ(item.window(), firstNativeWindow.get());
    EXPECT_GT(window->deviceGeneration, generation);
    generation = window->deviceGeneration;

    auto secondNativeWindow = std::make_unique<QQuickWindow>();
    item.setParentItem(secondNativeWindow->contentItem());
    ASSERT_EQ(item.window(), secondNativeWindow.get());
    EXPECT_GT(window->deviceGeneration, generation);
    generation = window->deviceGeneration;

    item.setParentItem(nullptr);
    EXPECT_EQ(item.window(), nullptr);
    EXPECT_GT(window->deviceGeneration, generation);
    EXPECT_EQ(window->pixelWidth, 0);
    window.reset();
  });
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, ItemCanBeDestroyedBeforeWindow) {
  TGFX_PRIVATE_ACCESS({
    auto item = std::make_unique<QQuickItem>();
    auto window = QGLWindow::MakeFrom(item.get(), false);
    ASSERT_NE(window, nullptr);
    item.reset();
    EXPECT_TRUE(window->quickItem.isNull());
    window.reset();
  });
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, QueuedCreationAfterWindowChangeIsRejected) {
  QQuickWindow first;
  QQuickWindow second;
  QQuickItem item;
  item.setParentItem(first.contentItem());
  auto window = QGLWindow::MakeFrom(&item);
  ASSERT_NE(window, nullptr);
  auto generation = window->deviceGeneration;
  QPointer<QOpenGLContext> pending = new QOpenGLContext();
  ASSERT_TRUE(pending->create());
  item.setParentItem(second.contentItem());
  EXPECT_FALSE(window->createDevice(pending.data(), generation));
  EXPECT_TRUE(pending.isNull());
  EXPECT_EQ(window->getDevice(), nullptr);
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, SceneGraphInvalidationResetsWindowState) {
  TGFX_PRIVATE_ACCESS({
    auto nativeWindow = std::make_unique<QQuickWindow>();
    QQuickItem item;
    item.setParentItem(nativeWindow->contentItem());
    ASSERT_EQ(item.window(), nativeWindow.get());
    auto window = QGLWindow::MakeFrom(&item, false);
    ASSERT_NE(window, nullptr);
    auto generation = window->deviceGeneration;
    item.setSize(QSizeF(32, 16));
    ASSERT_TRUE(
        QMetaObject::invokeMethod(nativeWindow.get(), "beforeSynchronizing", Qt::DirectConnection));
    EXPECT_GT(window->pixelWidth, 0);
    EXPECT_GT(window->pixelHeight, 0);
    ASSERT_TRUE(QMetaObject::invokeMethod(nativeWindow.get(), "sceneGraphInvalidated",
                                          Qt::DirectConnection));
    EXPECT_GT(window->deviceGeneration, generation);
    EXPECT_EQ(window->pixelWidth, 0);
    window.reset();
  });
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, DrawableProxyReturnsTextureSlotWhenDestroyed) {
  TGFX_PRIVATE_ACCESS({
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
    ASSERT_NE(proxy->getRenderTarget(), nullptr);
    ASSERT_EQ(window->textureSlots.size(), 1u);
    EXPECT_FALSE(window->textureSlots[0].available);
    proxy.reset();
    ASSERT_EQ(window->textureSlots.size(), 1u);
    EXPECT_TRUE(window->textureSlots[0].available);
  });
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, DrawableProxySurvivesWindowDestruction) {
  TGFX_PRIVATE_ACCESS({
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
      ASSERT_NE(proxy->getRenderTarget(), nullptr);
    }
    proxy->onDiscardFrame(nullptr);
    proxy->onPresentFrame(nullptr);
    proxy.reset();
  });
}

TGFX_TEST_PRIVATE(QGLWindowLifetimeTest, ResetDoesNotReleaseSharedDevice) {
  TGFX_PRIVATE_ACCESS({
    auto device = DevicePool::Make();
    ASSERT_NE(device, nullptr);
    auto first = std::shared_ptr<QGLWindow>(new QGLWindow(nullptr, false));
    first->weakThis = first;
    auto second = std::shared_ptr<QGLWindow>(new QGLWindow(nullptr, false));
    second->weakThis = second;
    first->_device = device;
    second->_device = device;
    first->resetDeviceState(1);
    EXPECT_TRUE(first->_device == nullptr);
    EXPECT_EQ(second->_device, device);
    auto context = device->lockContext();
    ASSERT_NE(context, nullptr);
    device->unlock();
  });
}

#endif

}  // namespace tgfx

#endif
