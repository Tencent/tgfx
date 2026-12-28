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

#pragma once

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-copy"
#include <QPointer>
#include <QQuickItem>
#pragma clang diagnostic pop
#include <QSGTexture>
#include <cstdint>
#include <vector>
#include "QGLDevice.h"
#include "tgfx/gpu/Window.h"

namespace tgfx {

class QGLDrawableProxy;

class QGLWindow : public Window {
 public:
  ~QGLWindow() override;

  /**
   * Creates a new QGLWindow from specified QQuickItem and shared context. This method can be called
   * from any thread. And the returned QGLWindow is safe to be used or destructed on other threads
   * after calling moveToThread(). The item may not be associated with a QQuickWindow yet; in that
   * case the window initializes its device once the item is associated with one. If the drawing
   * process is only performed within the updatePaintNode() method, you can set singleBufferMode to
   * true to reduce the memory usage. However, if you intend to perform drawing in other threads,
   * you must set singleBufferMode to false.
   */
  static std::shared_ptr<QGLWindow> MakeFrom(QQuickItem* quickItem, bool singleBufferMode = false,
                                             std::shared_ptr<ColorSpace> colorSpace = nullptr);

  /**
   * Changes the thread affinity for this object and its children.
   */
  void moveToThread(QThread* renderThread);

  /**
   * Returns the QSGTexture for the most recently presented frame. Returns nullptr if no frame has
   * been presented yet or if the scene graph has been invalidated. The returned QSGTexture is
   * owned by this window until the frame changes or the scene graph is invalidated. The caller
   * must not delete it.
   */
  QSGTexture* getQSGTexture();

  bool supportsReadback() const override {
    return true;
  }

 protected:
  std::shared_ptr<RenderTargetProxy> onCreateRenderTarget(Context* context) override;
  /**
   * Presents the given frame proxy to the Qt scene graph. Called by
   * QGLDrawableProxy::onPresentFrame().
   */
  void presentProxy(QGLDrawableProxy* proxy);

 private:
  struct TextureSlot {
    std::shared_ptr<RenderTargetProxy> proxy = nullptr;
    bool available = true;
  };

  std::weak_ptr<QGLWindow> weakThis;
  QPointer<QQuickItem> quickItem = nullptr;
  int maxTextureCount = 2;
  QPointer<QThread> renderThread = nullptr;
  std::vector<TextureSlot> textureSlots = {};
  QMetaObject::Connection itemConnection = {};
  QMetaObject::Connection destroyConnection = {};
  QMetaObject::Connection syncConnection = {};
  int pixelWidth = 0;
  int pixelHeight = 0;
  QMetaObject::Connection renderConnection = {};
  QMetaObject::Connection invalidateConnection = {};
  QPointer<QQuickWindow> attachedWindow = nullptr;
  std::shared_ptr<RenderTargetProxy> presentedProxy;
  std::shared_ptr<QSGTexture> presentedQSGTexture = nullptr;
  bool creatingDevice = false;
  std::shared_ptr<RenderTargetProxy> pendingProxy = nullptr;
  uint64_t deviceGeneration = 0;

  explicit QGLWindow(QQuickItem* quickItem, bool singleBufferMode = false,
                     std::shared_ptr<ColorSpace> colorSpace = nullptr);
  std::shared_ptr<RenderTargetProxy> acquireTexture(Context* context, int width, int height);
  void reuseTexture(const std::shared_ptr<RenderTargetProxy>& proxy);
  void initDevice();
  void attachWindow(QQuickWindow* window);
  void prepareDevice(QQuickWindow* window);
  bool createDevice(QOpenGLContext* context, uint64_t generation);
  void resetDeviceState(uint64_t generation);
  void requestUpdate();

  friend class QGLDrawableProxy;
};
}  // namespace tgfx
