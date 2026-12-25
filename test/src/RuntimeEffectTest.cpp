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

#include <cstring>
#include "BlurShader.h"
#include "CornerPinEffect.h"
#include "GainEffect.h"
#include "MixShader.h"
#include "MultisampleTestEffect.h"
#include "tgfx/core/Bitmap.h"
#include "tgfx/core/Data.h"
#include "tgfx/core/ImageFilter.h"
#include "tgfx/core/Pixmap.h"
#include "tgfx/gpu/GPU.h"
#include "tgfx/gpu/RuntimeEffect.h"
#include "utils/TestUtils.h"

namespace tgfx {
namespace {
constexpr int EffectSize = 16;

template <typename T>
std::shared_ptr<GPUBuffer> Upload(GPU* gpu, const T& data,
                                  uint32_t usage = GPUBufferUsage::UNIFORM) {
  auto buffer = gpu->createBuffer(sizeof(T), usage);
  auto ptr = buffer ? buffer->map() : nullptr;
  if (!ptr) {
    return nullptr;
  }
  memcpy(ptr, &data, sizeof(T));
  buffer->unmap();
  return buffer;
}

template <typename T>
std::shared_ptr<GPUBuffer> MakeShared(GPU* gpu, float z, float weight) {
  T data = {};
  data.transform[0][0] = data.transform[1][1] = 1;
  data.transform[2][2] = z;
  data.tint[0] = data.tint[1] = data.tint[2] = 1;
  data.opacity = 0.5f;
  data.weights[0][0] = weight;
  data.weights[1][0] = 1 - weight;
  return Upload(gpu, data);
}

class TwoPassEffect final : public RuntimeEffect {
 public:
  explicit TwoPassEffect(const std::shared_ptr<Image>& extra) : RuntimeEffect({extra}) {
  }

  bool onDraw(CommandEncoder* encoder, const std::vector<std::shared_ptr<Texture>>& inputs,
              std::shared_ptr<Texture> output, const Point&) const override {
    if (inputs.size() != 2 || !inputs[0] || !inputs[1]) {
      return false;
    }
    auto gpu = encoder->gpu();
    RenderPipelineDescriptor blur = {};
    RenderPipelineDescriptor mix = {};
    if (!BlurShader::Setup(gpu, &blur) || !MixShader::Setup(gpu, &mix)) {
      return false;
    }
    for (auto descriptor : {&blur, &mix}) {
      descriptor->vertex.bufferLayouts = {VertexBufferLayout({{"position", VertexFormat::Float2}})};
      descriptor->fragment.colorAttachments.push_back({});
    }
    auto& ds = blur.depthStencil;
    ds.format = PixelFormat::DEPTH24_STENCIL8;
    ds.depthCompare = CompareFunction::Less;
    ds.depthWriteEnabled = true;
    ds.stencilFront.compare = CompareFunction::Equal;
    ds.stencilBack = ds.stencilFront;
    auto first = gpu->createRenderPipeline(blur);
    auto second = gpu->createRenderPipeline(mix);
    auto depth = gpu->createTexture(TextureDescriptor(output->width(), output->height(), ds.format,
                                                      false, 1, TextureUsage::RENDER_ATTACHMENT));
    auto intermediate = gpu->createTexture(
        TextureDescriptor(output->width(), output->height(), output->format(), false, 1,
                          TextureUsage::RENDER_ATTACHMENT | TextureUsage::TEXTURE_BINDING));
    constexpr float quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
    auto vertices = Upload(gpu, quad, GPUBufferUsage::VERTEX);
    auto nearest = gpu->createSampler({AddressMode::ClampToEdge, AddressMode::ClampToEdge,
                                       FilterMode::Nearest, FilterMode::Nearest, MipmapMode::None});
    auto linear = gpu->createSampler({AddressMode::ClampToEdge, AddressMode::ClampToEdge,
                                      FilterMode::Linear, FilterMode::Linear, MipmapMode::None});
    auto normal = MakeShared<BlurShader::Shared>(gpu, 0.25f, 0.5f);
    auto behind = MakeShared<BlurShader::Shared>(gpu, 0.375f, 0.5f);
    auto front = MakeShared<BlurShader::Shared>(gpu, 0.125f, 0.5f);
    auto shared = MakeShared<MixShader::Shared>(gpu, 0.5f, 0.25f);
    MixShader::Params params = {};
    params.exposure = 1;
    params.lights[0].intensity = 1;
    params.lights[1].direction[0] = 0.25f / EffectSize;
    auto lighting = Upload(gpu, params);
    if (!first || !second || !depth || !intermediate || !vertices || !nearest || !linear ||
        !normal || !behind || !front || !shared || !lighting) {
      return false;
    }

    RenderPassDescriptor pass(intermediate, LoadAction::Clear, StoreAction::Store);
    // Without GL clip-depth conversion the first draw lands at 0.625 and fails the clear depth.
    pass.depthStencilAttachment =
        DepthStencilAttachment(depth, LoadAction::Clear, StoreAction::DontCare, 0.5f, false, 1);
    auto render = encoder->beginRenderPass(pass);
    if (!render) {
      return false;
    }
    render->setPipeline(first);
    render->setVertexBuffer(0, vertices);
    auto draw = [&](const std::shared_ptr<GPUBuffer>& args, size_t index, uint32_t reference) {
      render->setStencilReference(reference);
      render->setUniformBuffer(BlurShader::Uniforms::Shared, args, 0, args->size());
      render->setTexture(BlurShader::Textures::sourceImage, inputs[index], nearest);
      render->draw(PrimitiveType::TriangleStrip, 4);
    };
    draw(normal, 0, 1);
    draw(behind, 1, 1);  // Extra input must fail depth, even though stencil matches.
    draw(front, 1, 0);   // Extra input must fail stencil, even though depth passes.
    render->end();

    render = encoder->beginRenderPass(
        RenderPassDescriptor(output, LoadAction::Clear, StoreAction::Store));
    if (!render) {
      return false;
    }
    render->setPipeline(second);
    render->setVertexBuffer(0, vertices);
    render->setUniformBuffer(MixShader::Uniforms::Shared, shared, 0, shared->size());
    render->setUniformBuffer(MixShader::Uniforms::Params, lighting, 0, lighting->size());
    render->setTexture(MixShader::Textures::sourceImage, intermediate, nearest);
    render->setTexture(MixShader::Textures::extraImage, inputs[1], linear);
    render->draw(PrimitiveType::TriangleStrip, 4);
    render->end();
    return true;
  }
};

std::shared_ptr<Image> StripedImage(uint32_t even, uint32_t odd) {
  uint32_t data[EffectSize * EffectSize] = {};
  // Only the lower half has stripes. The extra input is sampled once, so reversing the
  // vertex Y axis cannot cancel between the two passes on that input.
  for (int i = EffectSize * EffectSize / 2; i < EffectSize * EffectSize; ++i) {
    data[i] = (i % 2 == 0) ? even : odd;
  }
  return Image::MakeFrom(ImageInfo::Make(EffectSize, EffectSize, ColorType::RGBA_8888),
                         Data::MakeWithCopy(data, sizeof(data)));
}
}  // namespace

TGFX_TEST(GPURenderTest, RuntimeEffectClipCoordinates) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context);
  // The triangle spans (-1, 1), (1, 1), (-1, -1). Check both sides of the
  // diagonal away from its edges, independently of the source texture's orientation.
  auto source = StripedImage(0, 0);
  ASSERT_TRUE(source);
  for (int samples : {1, 4}) {
    SCOPED_TRACE(samples);
    MultisampleConfig config = {};
    config.sampleCount = samples;
    auto filter = ImageFilter::Runtime(MultisampleTestEffect::Make(config));
    auto image = source->makeWithFilter(filter);
    auto surface = Surface::Make(context, EffectSize, EffectSize);
    ASSERT_TRUE(image && surface);
    surface->getCanvas()->drawImage(image);
    EXPECT_EQ(surface->getColor(6, 13), PMColor::Red());
    EXPECT_EQ(surface->getColor(6, 2), PMColor::Transparent());
  }
}

TGFX_TEST(GPURenderTest, RuntimeEffectCornerPinCoordinates) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context);
  EffectCache cache = {};
  constexpr uint8_t pixels[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
  auto image = Image::MakeFrom(ImageInfo::Make(2, 2, ColorType::RGBA_8888),
                               Data::MakeWithCopy(pixels, sizeof(pixels)));
  ASSERT_TRUE(image);
  // Map the source to a translated, non-square quad. Check each pass separately
  // so two inverted draws cannot cancel each other.
  auto effect = CornerPinEffect::Make(&cache, {5, 3}, {37, 3}, {37, 19}, {5, 19});
  auto filter = ImageFilter::Runtime(effect);
  for (int pass = 0; pass < 2; ++pass) {
    SCOPED_TRACE(pass);
    Point offset = {};
    image = image->makeWithFilter(filter, &offset);
    ASSERT_TRUE(image);
    EXPECT_EQ(offset, Point::Make(5, 3));
    EXPECT_EQ(image->width(), 32);
    EXPECT_EQ(image->height(), 16);
    for (auto origin : {ImageOrigin::TopLeft, ImageOrigin::BottomLeft}) {
      SCOPED_TRACE(origin == ImageOrigin::TopLeft ? "TopLeft" : "BottomLeft");
      auto texture = context->gpu()->createTexture(
          {40, 24, PixelFormat::RGBA_8888, false, 1,
           TextureUsage::TEXTURE_BINDING | TextureUsage::RENDER_ATTACHMENT});
      ASSERT_TRUE(texture);
      auto surface = Surface::MakeFrom(context, texture->getBackendTexture(), origin);
      ASSERT_TRUE(surface);
      auto canvas = surface->getCanvas();
      canvas->clear();
      canvas->drawImage(image, offset.x, offset.y);
      EXPECT_EQ(surface->getColor(2, 2), PMColor::Transparent());
      EXPECT_EQ(surface->getColor(9, 5), PMColor::Red());
      EXPECT_EQ(surface->getColor(32, 5), PMColor::Green());
      EXPECT_EQ(surface->getColor(9, 16), PMColor::Blue());
      EXPECT_EQ(surface->getColor(32, 16), PMColor::White());
    }
  }
}

TGFX_TEST(GPURenderTest, RuntimeEffectTwoPass) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context);
  auto source = StripedImage(0xff000000, 0xff0000ff);
  auto extra = StripedImage(0xff00ff00, 0xffff0000);
  ASSERT_TRUE(source && extra);
  auto filter = ImageFilter::Runtime(std::make_shared<TwoPassEffect>(extra));
  auto filtered = source->makeWithFilter(filter);
  auto surface = Surface::Make(context, EffectSize, EffectSize);
  ASSERT_TRUE(filtered && surface);
  surface->getCanvas()->drawImage(filtered);
  Bitmap bitmap(EffectSize, EffectSize, false, false);
  Pixmap pixels(bitmap);
  ASSERT_TRUE(surface->readPixels(pixels.info(), pixels.writablePixels()));
  // Blur samples both red neighbours of a black pixel. At a quarter-texel offset,
  // nearest keeps that red while linear mixes 3/4 green and 1/4 blue. The second
  // pass weights those samples 1:3. Shared opacity (0.5) cancels exp2(exposure).
  auto color = pixels.getColor(EffectSize / 2, 3 * EffectSize / 4);
  EXPECT_NEAR(color.red, 0.25f, 1.0f / 255);
  EXPECT_NEAR(color.green, 0.5625f, 1.0f / 255);
  EXPECT_NEAR(color.blue, 0.1875f, 1.0f / 255);
  EXPECT_NEAR(color.alpha, 1.0f, 1.0f / 255);
}
TGFX_TEST(GPURenderTest, RuntimeEffectGainExample) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context);
  // Opaque red above half-transparent green. A vertical flip must fail this test.
  constexpr uint32_t data[] = {0xff0000ff, 0xff0000ff, 0x80008000, 0x80008000};
  auto image = Image::MakeFrom(ImageInfo::Make(2, 2, ColorType::RGBA_8888),
                               Data::MakeWithCopy(data, sizeof(data)));
  ASSERT_TRUE(image);
  auto filtered = image->makeWithFilter(example::MakeGainFilter(0.5f));
  auto surface = Surface::Make(context, 2, 2);
  ASSERT_TRUE(filtered && surface);
  surface->getCanvas()->drawImage(filtered);
  Bitmap result(2, 2, false, false);
  Pixmap output(result);
  ASSERT_TRUE(surface->readPixels(output.info(), output.writablePixels()));
  auto top = output.getColor(0, 0);
  auto bottom = output.getColor(0, 1);
  EXPECT_NEAR(top.red, 0.5f, 1.0f / 255);
  EXPECT_NEAR(top.alpha, 1.0f, 1.0f / 255);
  EXPECT_NEAR(bottom.green, 0.5f, 1.0f / 255);
  EXPECT_NEAR(bottom.alpha, 128.0f / 255, 1.0f / 255);

  constexpr uint8_t mask[] = {128, 128, 128, 128};
  auto alpha = Image::MakeFrom(ImageInfo::Make(2, 2, ColorType::ALPHA_8),
                               Data::MakeWithCopy(mask, sizeof(mask)));
  ASSERT_TRUE(alpha);
  auto filteredMask = alpha->makeWithFilter(example::MakeGainFilter(0.5f));
  ASSERT_TRUE(filteredMask);
  surface->getCanvas()->clear();
  surface->getCanvas()->drawImage(filteredMask);
  ASSERT_TRUE(surface->readPixels(output.info(), output.writablePixels()));
  EXPECT_NEAR(output.getColor(0, 0).alpha, 128.0f / 255, 1.0f / 255);
}
}  // namespace tgfx
