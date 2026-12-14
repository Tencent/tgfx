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

#import "TGFXView.h"
#include "hello2d/LayerBuilder.h"
#include "tgfx/core/Surface.h"
#include "tgfx/gpu/Recording.h"

@implementation TGFXView {
  std::shared_ptr<tgfx::Window> tgfxWindow;
  std::shared_ptr<tgfx::Surface> surface;
  std::unique_ptr<hello2d::AppHost> appHost;
  tgfx::DisplayList displayList;
  std::shared_ptr<tgfx::Layer> contentLayer;
  int lastDrawIndex;
  std::unique_ptr<tgfx::Recording> lastRecording;
  int lastSurfaceWidth;
  int lastSurfaceHeight;
  bool presentImmediately;
}

- (instancetype)initWithCoder:(NSCoder*)coder {
  self = [super initWithCoder:coder];
  if (self) {
    self.device = MTLCreateSystemDefaultDevice();
    self.paused = YES;
    self.enableSetNeedsDisplay = NO;
  }
  return self;
}

- (void)setBounds:(CGRect)bounds {
  CGRect oldBounds = self.bounds;
  [super setBounds:bounds];
  if (oldBounds.size.width != bounds.size.width || oldBounds.size.height != bounds.size.height) {
    [self updateSize];
  }
}

- (void)setFrame:(CGRect)frame {
  CGRect oldRect = self.frame;
  [super setFrame:frame];
  if (oldRect.size.width != frame.size.width || oldRect.size.height != frame.size.height) {
    [self updateSize];
  }
}

- (void)setContentScaleFactor:(CGFloat)scaleFactor {
  CGFloat oldScaleFactor = self.contentScaleFactor;
  [super setContentScaleFactor:scaleFactor];
  if (oldScaleFactor != scaleFactor) {
    [self updateSize];
  }
}

- (void)updateSize {
  if (appHost == nullptr) {
    appHost = std::make_unique<hello2d::AppHost>();
    NSString* imagePath = [[NSBundle mainBundle] pathForResource:@"bridge" ofType:@"jpg"];
    auto image = tgfx::Image::MakeFromFile(imagePath.UTF8String);
    appHost->addImage("bridge", image);
    imagePath = [[NSBundle mainBundle] pathForResource:@"tgfx" ofType:@"png"];
    image = tgfx::Image::MakeFromFile(imagePath.UTF8String);
    appHost->addImage("TGFX", image);
    auto typeface = tgfx::Typeface::MakeFromName("PingFang SC", "");
    appHost->addTypeface("default", typeface);
    typeface = tgfx::Typeface::MakeFromName("Apple Color Emoji", "");
    appHost->addTypeface("emoji", typeface);
    lastDrawIndex = -1;
    lastSurfaceWidth = 0;
    lastSurfaceHeight = 0;
    presentImmediately = true;
    displayList.setRenderMode(tgfx::RenderMode::Tiled);
    displayList.setTileUpdateMode(tgfx::TileUpdateMode::Smooth);
    displayList.setMaxTileCount(1024);
  }
  lastSurfaceWidth = static_cast<int>(self.drawableSize.width);
  lastSurfaceHeight = static_cast<int>(self.drawableSize.height);
  [self applyCenteringTransform];
  if (tgfxWindow != nullptr) {
    surface = nullptr;
    presentImmediately = true;
  }
}

- (void)updateLayerTree:(int)drawIndex {
  if (appHost == nullptr) {
    [self updateSize];
  }
  auto numBuilders = hello2d::LayerBuilder::Count();
  auto index = (drawIndex % numBuilders);
  if (index != lastDrawIndex || !contentLayer) {
    auto builder = hello2d::LayerBuilder::GetByIndex(index);
    if (builder) {
      contentLayer = builder->buildLayerTree(appHost.get());
      if (contentLayer) {
        displayList.root()->removeChildren();
        displayList.root()->addChild(contentLayer);
        [self applyCenteringTransform];
      }
    }
    lastDrawIndex = index;
  }
}

- (void)updateZoomScaleAndOffset:(float)zoom offset:(CGPoint)offset {
  displayList.setZoomScale(zoom);
  displayList.setContentOffset(static_cast<float>(offset.x), static_cast<float>(offset.y));
}

- (void)applyCenteringTransform {
  if (lastSurfaceWidth > 0 && lastSurfaceHeight > 0 && contentLayer) {
    hello2d::LayerBuilder::ApplyCenteringTransform(
        contentLayer, static_cast<float>(lastSurfaceWidth), static_cast<float>(lastSurfaceHeight));
  }
}

- (void)draw {
  if (self.window == nil) {
    return;
  }
  if (tgfxWindow == nullptr) {
    tgfxWindow = tgfx::MetalWindow::MakeFrom(self);
  }
  if (tgfxWindow == nullptr) {
    return;
  }

  if (!presentImmediately && !displayList.hasContentChanged() && lastRecording == nullptr) {
    return;
  }

  auto device = tgfxWindow->getDevice();
  auto context = device->lockContext();
  if (context == nullptr) {
    return;
  }

  if (surface == nullptr) {
    surface = tgfx::Surface::MakeFrom(context, tgfxWindow);
  }
  if (surface == nullptr) {
    device->unlock();
    return;
  }

  auto canvas = surface->getCanvas();
  canvas->clear();
  hello2d::DrawBackground(canvas, surface->width(), surface->height(), self.layer.contentsScale);

  displayList.render(surface.get(), false);

  auto recording = context->flush();

  if (presentImmediately) {
    presentImmediately = false;
    lastRecording = nullptr;
    if (recording) {
      context->submit(std::move(recording));
    }
  } else {
    std::swap(lastRecording, recording);

    if (recording) {
      context->submit(std::move(recording));
    }
  }

  device->unlock();
}

@end
