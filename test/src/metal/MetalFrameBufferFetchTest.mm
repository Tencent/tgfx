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

#include <Metal/Metal.h>
#include "gpu/ShaderCaps.h"
#include "gpu/metal/MetalGPU.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Paint.h"
#include "tgfx/core/Surface.h"
#include "utils/TestUtils.h"

namespace tgfx {

static const char* FrameBufferFetchMSL = R"(
#include <metal_stdlib>
using namespace metal;

struct VertexOut {
    float4 position [[position]];
};

vertex VertexOut vertex_main(uint vertexID [[vertex_id]]) {
    VertexOut out;
    out.position = float4(0.0, 0.0, 0.0, 1.0);
    return out;
}

fragment float4 fragment_main(VertexOut in [[stage_in]], float4 dst [[color(0)]]) {
    return dst * 0.5;
}
)";

static bool DeviceCanReadColorAttachment(id<MTLDevice> device) {
  NSString* source = [NSString stringWithUTF8String:FrameBufferFetchMSL];
  NSError* error = nil;
  id<MTLLibrary> library = [device newLibraryWithSource:source options:nil error:&error];
  if (library == nil) {
    return false;
  }
  MTLRenderPipelineDescriptor* descriptor = [[MTLRenderPipelineDescriptor alloc] init];
  id<MTLFunction> vertexFunction = [library newFunctionWithName:@"vertex_main"];
  id<MTLFunction> fragmentFunction = [library newFunctionWithName:@"fragment_main"];
  descriptor.vertexFunction = vertexFunction;
  descriptor.fragmentFunction = fragmentFunction;
  descriptor.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
  id<MTLRenderPipelineState> pipeline = [device newRenderPipelineStateWithDescriptor:descriptor
                                                                               error:&error];
  bool supported = pipeline != nil;
  [pipeline release];
  [vertexFunction release];
  [fragmentFunction release];
  [descriptor release];
  [library release];
  return supported;
}

static uint32_t DrawDifferenceBlend(Context* context) {
  auto surface = Surface::Make(context, 8, 8);
  if (surface == nullptr) {
    return 0;
  }
  auto canvas = surface->getCanvas();
  canvas->clear(Color::Red());
  Paint paint = {};
  paint.setColor(Color::Blue());
  paint.setBlendMode(BlendMode::Difference);
  canvas->drawRect(Rect::MakeWH(8, 8), paint);
  uint32_t pixels[64] = {};
  auto info = ImageInfo::Make(8, 8, ColorType::RGBA_8888, AlphaType::Premultiplied);
  if (!surface->readPixels(info, pixels)) {
    return 0;
  }
  return pixels[36];
}

TGFX_TEST(MetalFrameBufferFetchTest, ShaderCapsMatchDevice) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto gpu = static_cast<MetalGPU*>(context->gpu());
  EXPECT_EQ(context->shaderCaps()->frameBufferFetchSupport,
            DeviceCanReadColorAttachment(gpu->device()));
}

TGFX_TEST(MetalFrameBufferFetchTest, DstReadBlendMode) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  // Difference of opaque blue over opaque red is opaque magenta (RGBA bytes FF 00 FF FF).
  EXPECT_EQ(DrawDifferenceBlend(context), 0xFFFF00FFu);
}

TGFX_TEST(MetalFrameBufferFetchTest, DstReadBlendModeWithoutFrameBufferFetch) {
  ContextScope scope;
  auto context = scope.getContext();
  if (context == nullptr) {
    GTEST_SKIP() << "Metal backend not available";
  }
  auto shaderCaps = context->_shaderCaps;
  auto frameBufferFetchSupport = shaderCaps->frameBufferFetchSupport;
  shaderCaps->frameBufferFetchSupport = false;
  auto color = DrawDifferenceBlend(context);
  shaderCaps->frameBufferFetchSupport = frameBufferFetchSupport;
  EXPECT_EQ(color, 0xFFFF00FFu);
}

}  // namespace tgfx
