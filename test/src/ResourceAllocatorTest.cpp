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

#include <memory>
#include "core/images/TextureImage.h"
#include "gpu/DrawingManager.h"
#include "gpu/ProxyProvider.h"
#include "gpu/ResourceAllocator.h"
#include "gpu/processors/ConstColorProcessor.h"
#include "gpu/processors/DeviceSpaceTextureEffect.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/processors/TextureGradientColorizer.h"
#include "gpu/proxies/GPUShapeProxy.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/proxies/TextureRenderTargetProxy.h"
#include "gpu/proxies/VertexBufferView.h"
#include "gpu/tasks/AtlasUploadTask.h"
#include "gpu/tasks/RuntimeDrawTask.h"
#include "layers/processors/GlassRefractionFragmentProcessor.h"
#include "layers/processors/GlassShapeGeometryFragmentProcessor.h"
#include "tgfx/core/Canvas.h"
#include "tgfx/core/Surface.h"
#include "tgfx/core/SurfaceReadback.h"
#include "tgfx/gpu/CommandBuffer.h"
#include "tgfx/gpu/CommandEncoder.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/GPU.h"
#include "tgfx/gpu/RenderPass.h"
#include "tgfx/gpu/RuntimeEffect.h"
#include "tgfx/gpu/Texture.h"
#include "utils/TestUtils.h"

namespace tgfx {
namespace {
class FailingTarget final : public TextureRenderTargetProxy {
 public:
  explicit FailingTarget(Context* context, int* attempts = nullptr)
      : TextureRenderTargetProxy(8, 8, PixelFormat::RGBA_8888, 1), attempts(attempts) {
    this->context = context;
  }

 private:
  std::shared_ptr<TextureView> onMakeTexture(Context*) const override {
    if (attempts) {
      ++*attempts;
    }
    return nullptr;
  }

  int* attempts;
};

}  // namespace

TGFX_TEST(ResourceAllocatorTest, ResourceAllocationFailureIsLocal) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  for (bool retainTarget : {false, true}) {
    SCOPED_TRACE(retainTarget);
    int attempts = 0;
    auto failing = std::make_shared<FailingTarget>(context, &attempts);
    context->drawingManager()->addOpsRenderTask(failing, {}, PMColor::Red());
    if (!retainTarget) {
      failing.reset();
    }
    // A later temporary can retry the same pending allocation after the first draw fails.
    auto next = RenderTargetProxy::Make(context, 8, 8, false);
    ASSERT_NE(next, nullptr);
    context->drawingManager()->addOpsRenderTask(next, {}, PMColor::Blue());
    auto surface = Surface::Make(context, 8, 8);
    ASSERT_NE(surface, nullptr);
    surface->getCanvas()->drawImage(TextureImage::Wrap(next->asTextureProxy(), nullptr));
    next.reset();

    auto recording = context->flush();
    ASSERT_NE(recording, nullptr);
    EXPECT_TRUE(context->submit(std::move(recording), true));
    // Only the draw task should attempt allocation, even for a shareable target.
    EXPECT_EQ(attempts, 1);
    EXPECT_EQ(surface->getColor(0, 0), PMColor::Blue());
  }
}

TGFX_TEST(ResourceAllocatorTest, RetrySharedAllocationAfterFailure) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto first = std::make_shared<FailingTarget>(context);
  auto next = RenderTargetProxy::Make(context, 8, 8, false);
  std::weak_ptr<RenderTargetProxy> weakFirst = first;
  std::weak_ptr<RenderTargetProxy> weakNext = next;
  manager->addOpsRenderTask(std::move(first), {}, PMColor::Red());
  manager->addOpsRenderTask(std::move(next), {}, PMColor::Blue());
  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto a = weakFirst.lock();
  auto b = weakNext.lock();
  ASSERT_TRUE(a && b);
  EXPECT_EQ(a->getTextureView(), nullptr);
  auto view = b->getTextureView();
  ASSERT_NE(view, nullptr);
  // The first proxy always fails to allocate. Only a shared retry can supply its view.
  EXPECT_EQ(a->getTextureView(), view);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
}

TGFX_TEST(ResourceAllocatorTest, ReuseDisjointTemporaryRenderTargets) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto manager = context->drawingManager();
  auto targetA = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetA != nullptr);
  std::weak_ptr<RenderTargetProxy> weakA = targetA;
  manager->addOpsRenderTask(targetA, {}, PMColor::Red());
  auto targetB = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetB != nullptr);
  std::weak_ptr<RenderTargetProxy> weakB = targetB;
  auto blue =
      ConstColorProcessor::Make(context->drawingAllocator(), PMColor::Blue(), InputMode::Ignore);
  ASSERT_TRUE(manager->fillRTWithFP(targetB, std::move(blue), 0));

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  // A reference released between flush and preparation should not pin the backing storage.
  targetA.reset();
  targetB.reset();
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto lockedA = weakA.lock();
  auto lockedB = weakB.lock();
  ASSERT_TRUE(lockedA != nullptr && lockedB != nullptr);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
#ifdef TGFX_TEST_ACCESS_PRIVATE
  std::weak_ptr pending = lockedA->asTextureProxy()->pendingAllocation;
  ASSERT_FALSE(pending.expired());
  EXPECT_EQ(pending.lock(), lockedB->asTextureProxy()->pendingAllocation);
  EXPECT_EQ(pending.lock()->resource, nullptr);
#endif
  ASSERT_NE(lockedA->getTextureView(), nullptr);
#ifdef TGFX_TEST_ACCESS_PRIVATE
  EXPECT_EQ(lockedA->asTextureProxy()->pendingAllocation, nullptr);
  EXPECT_FALSE(pending.expired());
#endif
  EXPECT_EQ(lockedA->getTextureView().get(), lockedB->getTextureView().get());
#ifdef TGFX_TEST_ACCESS_PRIVATE
  EXPECT_TRUE(pending.expired());
#endif
  EXPECT_EQ(lockedA->getRenderTarget().get(), lockedB->getRenderTarget().get());
}

TGFX_TEST(ResourceAllocatorTest, ReuseDisjointMSAATemporaryRenderTargets) {
  // Observe the actual attachments without retaining the proxies during preparation.
  class ObservedTarget final : public TextureRenderTargetProxy {
   public:
    ObservedTarget(Context* context, int sampleCount, std::shared_ptr<RenderTarget>* observed)
        : TextureRenderTargetProxy(8, 8, PixelFormat::RGBA_8888, sampleCount), observed(observed) {
      this->context = context;
    }

    std::shared_ptr<RenderTarget> getRenderTarget() const override {
      auto target = TextureRenderTargetProxy::getRenderTarget();
      *observed = target;
      return target;
    }

   private:
    std::shared_ptr<RenderTarget>* observed;
  };

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto sampleCount = context->gpu()->getSampleCount(4, PixelFormat::RGBA_8888);
  if (sampleCount <= 1) {
    GTEST_SKIP() << "4x MSAA is not supported.";
  }
  auto surface = Surface::Make(context, 16, 8);
  ASSERT_NE(surface, nullptr);
  auto manager = context->drawingManager();
  auto drawAndCopy = [&](PMColor color, std::shared_ptr<RenderTarget>* observed) {
    auto target = std::make_shared<ObservedTarget>(context, sampleCount, observed);
    auto copy = context->proxyProvider()->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
    manager->addOpsRenderTask(target, {}, color);
    manager->addRenderTargetCopyTask(std::move(target), copy);
    return copy;
  };
  std::shared_ptr<RenderTarget> observedA = nullptr;
  std::shared_ptr<RenderTarget> observedB = nullptr;
  auto copyA = drawAndCopy(PMColor::Red(), &observedA);
  auto copyB = drawAndCopy(PMColor::Blue(), &observedB);
  surface->getCanvas()->drawImage(TextureImage::Wrap(copyA, nullptr));
  surface->getCanvas()->drawImage(TextureImage::Wrap(copyB, nullptr), 8, 0);
  ASSERT_TRUE(context->flushAndSubmit(true));

  ASSERT_NE(observedA, nullptr);
  ASSERT_NE(observedB, nullptr);
  auto renderTexture = observedA->getRenderTexture();
  auto resolveTexture = observedA->getSampleTexture();
  ASSERT_NE(renderTexture, nullptr);
  ASSERT_NE(resolveTexture, nullptr);
  EXPECT_EQ(observedB->getRenderTexture(), renderTexture);
  EXPECT_EQ(observedB->getSampleTexture(), resolveTexture);
  EXPECT_EQ(renderTexture->sampleCount(), sampleCount);
  EXPECT_EQ(resolveTexture->sampleCount(), 1);
  EXPECT_EQ(surface->getColor(4, 4), PMColor::Red());
  EXPECT_EQ(surface->getColor(12, 4), PMColor::Blue());
}

TGFX_TEST(ResourceAllocatorTest, KeepOverlappingTemporaryRenderTargetsSeparate) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto manager = context->drawingManager();
  auto targetA = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetA != nullptr);
  std::weak_ptr<RenderTargetProxy> weakA = targetA;
  manager->addOpsRenderTask(targetA, {}, PMColor::Red());
  auto targetB = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetB != nullptr);
  std::weak_ptr<RenderTargetProxy> weakB = targetB;
  manager->addRenderTargetCopyTask(targetA, targetB->asTextureProxy());
  targetA = nullptr;
  targetB = nullptr;

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto lockedA = weakA.lock();
  auto lockedB = weakB.lock();
  ASSERT_TRUE(lockedA != nullptr && lockedB != nullptr);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
  EXPECT_NE(lockedA->getTextureView().get(), lockedB->getTextureView().get());
  EXPECT_NE(lockedA->getRenderTarget().get(), lockedB->getRenderTarget().get());
}

TGFX_TEST(ResourceAllocatorTest, ExternallyHeldTemporaryRenderTargetNotReused) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_TRUE(context != nullptr);
  auto manager = context->drawingManager();
  auto heldA = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(heldA != nullptr);
  manager->addOpsRenderTask(heldA, {}, PMColor::Red());
  auto targetB = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetB != nullptr);
  std::weak_ptr<RenderTargetProxy> weakB = targetB;
  manager->addOpsRenderTask(std::move(targetB), {}, PMColor::Blue());

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto lockedB = weakB.lock();
  ASSERT_TRUE(lockedB != nullptr);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
  EXPECT_NE(heldA->getTextureView().get(), lockedB->getTextureView().get());
  EXPECT_NE(heldA->getRenderTarget().get(), lockedB->getRenderTarget().get());
}

TGFX_TEST(ResourceAllocatorTest, TemporaryRenderTargetsRetainedAfterFlush) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto first = RenderTargetProxy::Make(context, 8, 8, false);
  auto second = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(first && second);
  std::weak_ptr<RenderTargetProxy> weakFirst = first;
  std::weak_ptr<RenderTargetProxy> weakSecond = second;
  manager->addOpsRenderTask(std::move(first), {}, PMColor::Red());
  manager->addOpsRenderTask(std::move(second), {}, PMColor::Blue());

  auto recording = context->flush();
  ASSERT_NE(recording, nullptr);
  first = weakFirst.lock();
  second = weakSecond.lock();
  ASSERT_TRUE(first && second);
  ASSERT_TRUE(context->submit(std::move(recording), true));
  ASSERT_NE(first->getRenderTarget(), nullptr);
  ASSERT_NE(second->getRenderTarget(), nullptr);
  EXPECT_NE(first->getRenderTarget().get(), second->getRenderTarget().get());
}

TGFX_TEST(ResourceAllocatorTest, CopyTextureReuseEligibility) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto source = RenderTargetProxy::Make(context, 32, 32, false);
  ASSERT_NE(source, nullptr);
  manager->addOpsRenderTask(source, {}, PMColor::Red());

  // All copies have 16x16 backing storage, including the padded 9x9 destination.
  auto addCopy = [&](int size, int offset, const UniqueKey& key = {}) {
    auto copy = context->proxyProvider()->createTextureProxy(
        key, size, size, PixelFormat::RGBA_8888, false, ImageOrigin::TopLeft, BackingFit::Approx);
    manager->addRenderTargetCopyTask(source, copy, offset, offset);
    return copy;
  };
  auto held = addCopy(16, 0);
  auto key = UniqueKey::Make();
  std::weak_ptr<TextureProxy> cached = addCopy(16, 0, key);
  std::weak_ptr<TextureProxy> partial = addCopy(9, 23);
  auto target = RenderTargetProxy::Make(context, 16, 16, false);
  std::weak_ptr<RenderTargetProxy> attachment = target;
  manager->addOpsRenderTask(std::move(target), {}, PMColor::Blue());
  std::weak_ptr<TextureProxy> first = addCopy(16, 16);
  std::weak_ptr<TextureProxy> second = addCopy(16, 4);

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto keyed = cached.lock();
  auto padded = partial.lock();
  auto rt = attachment.lock();
  auto a = first.lock();
  auto b = second.lock();
  ASSERT_TRUE(held && keyed && padded && rt && a && b);
  ASSERT_EQ(padded->backingStoreWidth(), 16);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
  auto view = a->getTextureView();
  ASSERT_NE(view, nullptr);
  EXPECT_EQ(view.get(), b->getTextureView().get());
  EXPECT_NE(view.get(), held->getTextureView().get());
  EXPECT_NE(view.get(), keyed->getTextureView().get());
  EXPECT_EQ(view.get(), padded->getTextureView().get());
  EXPECT_NE(view.get(), rt->getTextureView().get());
}

namespace {
enum class RetainedTexture { Input, Output };

class RetainingEffect final : public RuntimeEffect {
 public:
  explicit RetainingEffect(RetainedTexture which) : which(which) {
  }

  bool onDraw(CommandEncoder* encoder, const std::vector<std::shared_ptr<Texture>>& inputs,
              std::shared_ptr<Texture> output, const Point&) const override {
    if (!saved) {
      saved = which == RetainedTexture::Input ? inputs.front() : output;
      auto pass = encoder->beginRenderPass(
          RenderPassDescriptor(output, LoadAction::Clear, StoreAction::Store, PMColor::Red()));
      if (!pass) {
        return false;
      }
      pass->end();
    } else {
      encoder->copyTextureToTexture(saved, Rect::MakeWH(16, 16), output, Point::Zero());
    }
    return true;
  }

 private:
  RetainedTexture which;
  mutable std::shared_ptr<Texture> saved = nullptr;
};

void CheckRetainedTexture(RetainedTexture which, ImageOrigin inputOrigin = ImageOrigin::TopLeft,
                          bool acrossSubmissions = false) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto makeTarget = [&] { return RenderTargetProxy::Make(context, 16, 16, false); };
  auto input = RenderTargetProxy::Make(context, 16, 16, false, 1, false, inputOrigin);
  auto output = makeTarget();
  auto blue = makeTarget();
  auto result = makeTarget();
  ASSERT_TRUE(input && output && blue && result);
  auto effect = std::make_shared<RetainingEffect>(which);
  manager->addOpsRenderTask(input, {}, PMColor::Red());
  manager->addRuntimeDrawTask(output, {{input->asTextureProxy(), nullptr}}, effect, Point::Zero());

  // Only the retained texture's proxy is eligible to supply storage to the blue draw.
  auto other = which == RetainedTexture::Input ? output : input;
  input.reset();
  output.reset();
  if (acrossSubmissions) {
    // Release the first batch's proxies before the cache looks for a matching blue target.
    ASSERT_TRUE(context->flushAndSubmit(true));
  }
  manager->addOpsRenderTask(std::move(blue), {}, PMColor::Blue());
  manager->addRuntimeDrawTask(result, {{other->asTextureProxy(), nullptr}}, effect, Point::Zero());

  auto surface = Surface::Make(context, 16, 16);
  ASSERT_NE(surface, nullptr);
  surface->getCanvas()->drawImage(TextureImage::Wrap(result->asTextureProxy(), nullptr));
  ASSERT_TRUE(context->flushAndSubmit(true));
  EXPECT_EQ(surface->getColor(0, 0), PMColor::Red());
}
}  // namespace

TGFX_TEST(ResourceAllocatorTest, RetainRuntimeInput) {
  CheckRetainedTexture(RetainedTexture::Input);
}

TGFX_TEST(ResourceAllocatorTest, RetainRuntimeConvertedInput) {
  // A bottom-left input requires a temporary top-left texture during encoding.
  CheckRetainedTexture(RetainedTexture::Input, ImageOrigin::BottomLeft);
}

TGFX_TEST(ResourceAllocatorTest, RetainRuntimeOutput) {
  CheckRetainedTexture(RetainedTexture::Output);
}

TGFX_TEST(ResourceAllocatorTest, RetainRuntimeInputAcrossSubmissions) {
  CheckRetainedTexture(RetainedTexture::Input, ImageOrigin::TopLeft, true);
}

TGFX_TEST(ResourceAllocatorTest, RetainRuntimeOutputAcrossSubmissions) {
  CheckRetainedTexture(RetainedTexture::Output, ImageOrigin::TopLeft, true);
}

TGFX_TEST(ResourceAllocatorTest, ResourceOriginIsolation) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto source = RenderTargetProxy::Make(context, 32, 32, false);
  ASSERT_NE(source, nullptr);
  manager->addOpsRenderTask(source, {}, PMColor::Red());
  auto addCopy = [&](ImageOrigin origin) -> std::weak_ptr<TextureProxy> {
    auto dest = context->proxyProvider()->createTextureProxy({}, 16, 16, PixelFormat::RGBA_8888,
                                                             false, origin);
    manager->addRenderTargetCopyTask(source, dest, 0, 0);
    return dest;
  };
  auto first = addCopy(ImageOrigin::TopLeft);
  auto middle = addCopy(ImageOrigin::BottomLeft);
  auto last = addCopy(ImageOrigin::TopLeft);
  ASSERT_FALSE(first.expired() || middle.expired() || last.expired());
  // Origin can change on a cache hit, but proxies sharing a live view must agree on it.
#ifdef TGFX_TEST_ACCESS_PRIVATE
  auto key = first.lock()->onGetScratchKey();
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, middle.lock()->onGetScratchKey());
  EXPECT_EQ(key, last.lock()->onGetScratchKey());
#endif

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  auto a = first.lock();
  auto b = middle.lock();
  auto c = last.lock();
  ASSERT_TRUE(a && b && c);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
  auto top = a->getTextureView();
  auto bottom = b->getTextureView();
  ASSERT_TRUE(top && bottom);
  EXPECT_EQ(top, c->getTextureView());
  EXPECT_NE(top, bottom);
  EXPECT_EQ(top->origin(), ImageOrigin::TopLeft);
  EXPECT_EQ(bottom->origin(), ImageOrigin::BottomLeft);
}

TGFX_TEST(ResourceAllocatorTest, ResourceScratchKeyCompatibility) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto provider = context->proxyProvider();
  auto texture = provider->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
  auto compatible = provider->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
  auto mipmapped = provider->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888, true);
  auto target = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(texture && compatible && mipmapped && target);
#ifdef TGFX_TEST_ACCESS_PRIVATE
  auto external = std::shared_ptr<TextureRenderTargetProxy>(new TextureRenderTargetProxy(
      8, 8, PixelFormat::RGBA_8888, 1, false, ImageOrigin::TopLeft, true));
  EXPECT_FALSE(external->batchViewKey());
  auto key = texture->onGetScratchKey();
  ASSERT_FALSE(key.empty());
  EXPECT_EQ(key, compatible->onGetScratchKey());
  EXPECT_NE(key, mipmapped->onGetScratchKey());
  EXPECT_NE(key, target->asTextureProxy()->onGetScratchKey());
  texture->assignUniqueKey(UniqueKey::Make());
  EXPECT_FALSE(texture->batchViewKey());
  auto readback = provider->createReadbackBufferProxy();
  ASSERT_NE(readback, nullptr);
  EXPECT_FALSE(readback->batchViewKey());
  auto targetKey = target->asTextureProxy()->onGetScratchKey();
  auto textureView = compatible->getTextureView();
  auto targetView = target->getTextureView();
  ASSERT_TRUE(textureView && targetView);
  EXPECT_EQ(key, textureView->scratchKey);
  EXPECT_EQ(targetKey, targetView->scratchKey);
#endif
}

TGFX_TEST(ResourceAllocatorTest, SameTaskRepeatedResourceNotReused) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto first = RenderTargetProxy::Make(context, 8, 8, false);
  auto repeated = RenderTargetProxy::Make(context, 8, 8, false);
  auto control = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(first && repeated && control);
  std::weak_ptr<RenderTargetProxy> weakFirst = first;
  std::weak_ptr<RenderTargetProxy> weakRepeated = repeated;
  std::weak_ptr<RenderTargetProxy> weakControl = control;
  manager->addOpsRenderTask(std::move(first), {}, PMColor::Red());
  // Use the same proxy as input and output for planning only. Never encode the feedback loop.
  auto effect = TextureEffect::Make(context->drawingAllocator(), repeated->asTextureProxy());
  ASSERT_TRUE(manager->fillRTWithFP(std::move(repeated), std::move(effect), 0));
  manager->addOpsRenderTask(std::move(control), {}, PMColor::Blue());

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  first = weakFirst.lock();
  repeated = weakRepeated.lock();
  control = weakControl.lock();
  ASSERT_TRUE(first && repeated && control);
  auto view = first->getTextureView();
  ASSERT_NE(view, nullptr);
  ASSERT_NE(repeated->getTextureView(), nullptr);
  EXPECT_NE(repeated->getTextureView(), view);
  EXPECT_EQ(control->getTextureView(), view);
  ASSERT_NE(encoder->finish(), nullptr);
  buffer->reset();
}

// These tests inspect the current drawing buffer. MSVC lacks clang's -fno-access-control.
#ifdef TGFX_TEST_ACCESS_PRIVATE
TGFX_TEST(ResourceAllocatorTest, SharedCompositeExcludesOnlyItsChildren) {
  struct Pair {
    std::shared_ptr<TextureProxy> textures[2] = {};
    void prepare(ResourceAllocator* allocator) const {
      for (const auto& texture : textures) {
        allocator->acquire(texture);
      }
    }
  };
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto pair = std::make_shared<Pair>();
  for (auto& texture : pair->textures) {
    texture = context->proxyProvider()->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
  }
  auto sibling = context->proxyProvider()->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
  auto retained = pair;
  ResourceAllocator resources;
  resources.acquire(pair);
  resources.acquire(sibling);
  ASSERT_EQ(resources.intervals.size(), 3u);
  for (size_t i = 0; i < 2; ++i) {
    EXPECT_EQ(resources.intervals[i].proxy.lock(), retained->textures[i]);
    EXPECT_FALSE(resources.intervals[i].canShare());
  }
  EXPECT_TRUE(resources.intervals[2].canShare());
}

TGFX_TEST(ResourceAllocatorTest, ProcessorDependencies) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto allocator = context->drawingAllocator();
  auto provider = context->proxyProvider();
  auto source = provider->createTextureProxy({}, 16, 16, PixelFormat::RGBA_8888);
  auto mask = provider->createTextureProxy({}, 16, 16, PixelFormat::ALPHA_8);
  auto edge = provider->createTextureProxy({}, 16, 16, PixelFormat::ALPHA_8);
  ASSERT_TRUE(source && mask && edge);
  auto device = DeviceSpaceTextureEffect::Make(allocator, source, Matrix::I());
  auto gradient = TextureGradientColorizer::Make(allocator, source);
  auto geometry = GlassUDFGeometryFragmentProcessor::Make(allocator, mask, edge, {}, true);
  auto glass = GlassRefractionFragmentProcessor::Make(allocator, source, std::move(geometry), {});
  ASSERT_TRUE(device && gradient && glass);
  ResourceAllocator resources;
  resources.prepareTask(device);
  resources.prepareTask(gradient);
  resources.prepareTask(glass);
  ASSERT_EQ(resources.intervals.size(), 3u);
  const auto& input = resources.intervals[resources.indices.at(source.get())];
  EXPECT_EQ(input.start, 0u);
  EXPECT_EQ(input.end, 2u);
  EXPECT_EQ(input.references, 3);
  EXPECT_EQ(resources.intervals[resources.indices.at(mask.get())].start, 2u);
  EXPECT_EQ(resources.intervals[resources.indices.at(edge.get())].start, 2u);
}

TGFX_TEST(ResourceAllocatorTest, ResourcePreparationUsesFinalTaskOrder) {
  class SampleTask final : public RenderTask {
   public:
    using RenderTask::RenderTask;
    std::shared_ptr<TextureProxy> input = nullptr;
    int prepareCount = 0;

    void prepare(ResourceAllocator* resources) override {
      ++prepareCount;
      resources->acquire(input);
    }

    void execute(CommandEncoder*) override {
    }
  };

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto current = manager->getDrawingBuffer();
  auto allocator = &current->drawingAllocator;
  auto last = allocator->make<SampleTask>(allocator);
  auto discarded = RenderTargetProxy::Make(context, 8, 8, false);
  auto first = RenderTargetProxy::Make(context, 8, 8, false);
  auto middle = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(discarded && first && middle);
  last->input = discarded->asTextureProxy();
  std::weak_ptr<RenderTargetProxy> weakDiscarded = discarded;
  discarded.reset();
  manager->addOpsRenderTask(first, {}, PMColor::Red());
  manager->addOpsRenderTask(middle, {}, PMColor::Blue());
  // The consumer was constructed first and retargeted before the batch was sealed.
  last->input = first->asTextureProxy();
  EXPECT_TRUE(weakDiscarded.expired());
  auto consumer = last.get();
  current->renderTasks.emplace_back(std::move(last));
  auto later = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_NE(later, nullptr);
  std::weak_ptr<RenderTargetProxy> weakLater = later;
  manager->addOpsRenderTask(std::move(later), {}, PMColor::Blue());
  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  EXPECT_EQ(consumer->prepareCount, 0);
  ResourceAllocator resources;
  buffer->prepareResources(&resources);
  EXPECT_EQ(consumer->prepareCount, 1);
  EXPECT_EQ(consumer->input, first->asTextureProxy());
  const auto& intervals = resources.intervals;
  ASSERT_EQ(intervals.size(), 3u);
  EXPECT_EQ(intervals[0].proxy.lock(), first->asTextureProxy());
  EXPECT_EQ(intervals[0].start, 0u);
  EXPECT_EQ(intervals[0].end, 2u);
  EXPECT_EQ(intervals[0].references, 2);
  EXPECT_EQ(intervals[1].proxy.lock(), middle->asTextureProxy());
  EXPECT_EQ(intervals[1].start, 1u);
  EXPECT_EQ(intervals[1].end, 1u);
  std::weak_ptr<RenderTargetProxy> weakFirst = first;
  std::weak_ptr<RenderTargetProxy> weakMiddle = middle;
  first.reset();
  middle.reset();
  resources.assign();
  auto a = weakFirst.lock();
  auto b = weakMiddle.lock();
  ASSERT_TRUE(a && b);
  ASSERT_NE(a->asTextureProxy()->pendingAllocation, nullptr);
  ASSERT_NE(b->asTextureProxy()->pendingAllocation, nullptr);
  EXPECT_NE(a->getTextureView(), b->getTextureView());
  later = weakLater.lock();
  ASSERT_NE(later, nullptr);
  EXPECT_EQ(b->getTextureView(), later->getTextureView());
}

namespace {
enum class SharedShapeHolder {
  None,
  Texture,
  ShapeProxy,
  SecondTask,
  RetainAfterFlush,
  ReleaseBeforeSubmit
};

class ShapeRequestTask final : public RenderTask {
 public:
  using RenderTask::RenderTask;
  std::shared_ptr<GPUShapeProxy> shapeProxy = nullptr;

  void prepare(ResourceAllocator* resources) override {
    resources->acquire(shapeProxy);
  }

  void execute(CommandEncoder*) override {
  }
};

void CheckSharedShapeProxyReuse(SharedShapeHolder holder) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto current = manager->getDrawingBuffer();
  auto allocator = &current->drawingAllocator;

  auto previous = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_NE(previous, nullptr);
  std::weak_ptr<TextureProxy> weakPrevious = previous->asTextureProxy();
  manager->addOpsRenderTask(std::move(previous), {}, PMColor::Red());

  auto target = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_NE(target, nullptr);
  auto texture = target->asTextureProxy();
  ASSERT_NE(texture, nullptr);
  target.reset();
  auto shapeProxy = std::make_shared<GPUShapeProxy>(Matrix::I(), nullptr, texture);
  std::weak_ptr<TextureProxy> weakTexture = texture;
  int taskCount = holder == SharedShapeHolder::SecondTask ? 2 : 1;
  for (int i = 0; i < taskCount; ++i) {
    auto task = allocator->make<ShapeRequestTask>(allocator);
    task->shapeProxy = shapeProxy;
    current->renderTasks.emplace_back(std::move(task));
  }
  std::weak_ptr<GPUShapeProxy> weakShape = shapeProxy;
  if (holder != SharedShapeHolder::Texture) {
    texture.reset();
  }
  if (holder != SharedShapeHolder::ShapeProxy && holder != SharedShapeHolder::ReleaseBeforeSubmit) {
    shapeProxy.reset();
  }

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  if (holder == SharedShapeHolder::RetainAfterFlush) {
    shapeProxy = weakShape.lock();
    ASSERT_NE(shapeProxy, nullptr);
  } else if (holder == SharedShapeHolder::ReleaseBeforeSubmit) {
    shapeProxy.reset();
  }
  auto encoder = buffer->prepareEncoding();
  ASSERT_NE(encoder, nullptr);
  ASSERT_NE(encoder->finish(), nullptr);
  auto lockedPrevious = weakPrevious.lock();
  auto lockedTexture = weakTexture.lock();
  ASSERT_TRUE(lockedPrevious != nullptr);
  ASSERT_TRUE(lockedTexture != nullptr);
  buffer->reset();
  auto previousView = lockedPrevious->getTextureView();
  auto textureView = lockedTexture->getTextureView();
  ASSERT_NE(previousView, nullptr);
  ASSERT_NE(textureView, nullptr);
  if (holder == SharedShapeHolder::None || holder == SharedShapeHolder::ReleaseBeforeSubmit) {
    EXPECT_EQ(textureView.get(), previousView.get());
  } else {
    EXPECT_NE(textureView.get(), previousView.get());
  }
}
}  // namespace

TGFX_TEST(ResourceAllocatorTest, SharedShapeProxyLifetimeAndReuse) {
  CheckSharedShapeProxyReuse(SharedShapeHolder::None);
  CheckSharedShapeProxyReuse(SharedShapeHolder::Texture);
  CheckSharedShapeProxyReuse(SharedShapeHolder::ShapeProxy);
  CheckSharedShapeProxyReuse(SharedShapeHolder::RetainAfterFlush);
  CheckSharedShapeProxyReuse(SharedShapeHolder::ReleaseBeforeSubmit);
}

TGFX_TEST(ResourceAllocatorTest, ShapeProxySharedByTasksIsNotReused) {
  CheckSharedShapeProxyReuse(SharedShapeHolder::SecondTask);
}

TGFX_TEST(ResourceAllocatorTest, NestedCompositeRetainsTexture) {
  struct OuterProxy {
    std::shared_ptr<GPUShapeProxy> shape;

    void prepare(ResourceAllocator* resources) const {
      resources->acquire(shape);
    }
  };

  class Consumer final : public RenderTask {
   public:
    using RenderTask::RenderTask;
    std::shared_ptr<OuterProxy> outer;

    void prepare(ResourceAllocator* resources) override {
      resources->acquire(outer);
    }

    void execute(CommandEncoder*) override {
      ASSERT_NE(outer->shape->getTextureProxy()->getTextureView(), nullptr);
    }
  };

  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto first = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_NE(first, nullptr);
  // The caller retains only the outer proxy. Its shape has a single owner.
  auto retained = std::make_shared<OuterProxy>();
  retained->shape = std::make_shared<GPUShapeProxy>(Matrix::I(), nullptr, first->asTextureProxy());
  manager->addOpsRenderTask(std::move(first), {}, PMColor::Red());
  auto allocator = manager->drawingAllocator();
  auto consumer = allocator->make<Consumer>(allocator);
  consumer->outer = retained;
  manager->getDrawingBuffer()->renderTasks.emplace_back(std::move(consumer));

  auto second = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_NE(second, nullptr);
  manager->addOpsRenderTask(std::move(second), {}, PMColor::Blue());
  ASSERT_TRUE(context->flushAndSubmit(true));

  auto surface = Surface::Make(context, 8, 8);
  ASSERT_NE(surface, nullptr);
  auto image = TextureImage::Wrap(retained->shape->getTextureProxy(), nullptr);
  ASSERT_NE(image, nullptr);
  surface->getCanvas()->drawImage(image);
  EXPECT_EQ(surface->getColor(0, 0), PMColor::Red());
}

TGFX_TEST(ResourceAllocatorTest, MipmapGenerationExtendsUse) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  for (int i = 0; i < 2; ++i) {
    auto target = RenderTargetProxy::Make(context, 16, 16, false, 1, true);
    ASSERT_NE(target, nullptr);
    manager->addOpsRenderTask(std::move(target), {}, PMColor::Red());
  }
  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  ResourceAllocator resources;
  buffer->prepareResources(&resources);
  ASSERT_EQ(resources.intervals.size(), 2u);
  EXPECT_EQ(resources.intervals[0].end, 1u);
  EXPECT_EQ(resources.intervals[1].start, 2u);
  EXPECT_EQ(resources.intervals[1].end, 3u);
  resources.assign();
  auto first = resources.intervals[0].proxy.lock();
  auto second = resources.intervals[1].proxy.lock();
  ASSERT_TRUE(first && second);
  ASSERT_NE(first->pendingAllocation, nullptr);
  EXPECT_EQ(first->pendingAllocation, second->pendingAllocation);
  buffer->reset();
}

TGFX_TEST(ResourceAllocatorTest, ResourceTimeline) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto manager = context->drawingManager();
  auto drawingBuffer = manager->getDrawingBuffer();
  ASSERT_NE(drawingBuffer, nullptr);

  auto atlasTexture =
      context->proxyProvider()->createTextureProxy({}, 8, 8, PixelFormat::RGBA_8888);
  ASSERT_NE(atlasTexture, nullptr);
  auto atlasTask = AtlasUploadTask::Make(&drawingBuffer->drawingAllocator, atlasTexture);
  ASSERT_NE(atlasTask, nullptr);
  drawingBuffer->atlasTasks.emplace_back(std::move(atlasTask));

  auto renderTarget = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_NE(renderTarget, nullptr);
  auto surface = Surface::MakeFrom(renderTarget, 0, false);
  ASSERT_NE(surface, nullptr);
  auto atlasEffect = TextureEffect::Make(&drawingBuffer->drawingAllocator, atlasTexture);
  ASSERT_TRUE(manager->fillRTWithFP(renderTarget, std::move(atlasEffect), 0));
  auto readback = surface->asyncReadPixels(Rect::MakeWH(1, 1));
  ASSERT_NE(readback, nullptr);
  auto readbackBuffer = readback->proxy;
  auto vertexBuffer = context->proxyProvider()->sharedVertexBuffer;
  ASSERT_NE(readbackBuffer, nullptr);
  ASSERT_NE(vertexBuffer, nullptr);

  auto buffer = manager->flush();
  ASSERT_NE(buffer, nullptr);
  ResourceAllocator resources;
  buffer->prepareResources(&resources);
  EXPECT_EQ(resources.firstRenderTaskIndex, 2u);
  ASSERT_EQ(resources.intervals.size(), 4u);

  const auto& upload = resources.intervals[0];
  EXPECT_EQ(upload.proxy.lock().get(), vertexBuffer.get());
  EXPECT_EQ(upload.start, 0u);
  EXPECT_EQ(upload.end, 2u);
  EXPECT_EQ(upload.references, 2);
  EXPECT_FALSE(upload.reuseAllowed);

  const auto& atlas = resources.intervals[1];
  EXPECT_EQ(atlas.proxy.lock().get(), atlasTexture.get());
  EXPECT_EQ(atlas.start, 1u);
  EXPECT_EQ(atlas.end, 2u);
  EXPECT_EQ(atlas.references, 2);

  const auto& target = resources.intervals[2];
  EXPECT_EQ(target.proxy.lock().get(), renderTarget->asTextureProxy().get());
  EXPECT_EQ(target.start, 2u);
  EXPECT_EQ(target.end, 3u);
  EXPECT_EQ(target.references, 2);
  EXPECT_TRUE(target.reuseAllowed);

  const auto& readbackInterval = resources.intervals[3];
  EXPECT_EQ(readbackInterval.proxy.lock().get(), readbackBuffer.get());
  EXPECT_EQ(readbackInterval.start, 3u);
  EXPECT_EQ(readbackInterval.end, 3u);
  EXPECT_EQ(readbackInterval.references, 1);
  EXPECT_FALSE(readbackInterval.reuseAllowed);
}

TGFX_TEST(ResourceAllocatorTest, ResourceTimelineIncludesSharedBuffers) {
  struct RequestTask final {
    std::shared_ptr<VertexBufferView> view = nullptr;

    void prepare(ResourceAllocator* resources) {
      resources->acquire(view);
    }
  };
  auto proxy = std::shared_ptr<GPUBufferProxy>(new GPUBufferProxy());
  auto view = std::make_shared<VertexBufferView>(proxy, 0, 16);
  RequestTask first;
  RequestTask last;
  first.view = view;
  last.view = view;

  ResourceAllocator resources;
  resources.prepareTask(&first);
  resources.prepareTask(&last);
  ASSERT_EQ(resources.intervals.size(), 1u);
  const auto& interval = resources.intervals.front();
  EXPECT_EQ(interval.proxy.lock(), proxy);
  EXPECT_EQ(interval.start, 0u);
  EXPECT_EQ(interval.end, 1u);
  EXPECT_EQ(interval.references, 2);
  EXPECT_FALSE(interval.canShare());
}

namespace {
class ForwardingRenderTargetProxy final : public RenderTargetProxy {
 public:
  explicit ForwardingRenderTargetProxy(std::shared_ptr<RenderTargetProxy> target)
      : target(std::move(target)) {
  }

  Context* getContext() const override {
    return target->getContext();
  }

  int width() const override {
    return target->width();
  }

  int height() const override {
    return target->height();
  }

  PixelFormat format() const override {
    return target->format();
  }

  int sampleCount() const override {
    return target->sampleCount();
  }

  ImageOrigin origin() const override {
    return target->origin();
  }

  bool externallyOwned() const override {
    return target->externallyOwned();
  }

  std::shared_ptr<TextureProxy> asTextureProxy() const override {
    return target->asTextureProxy();
  }

  std::shared_ptr<TextureView> getTextureView() const override {
    return target->getTextureView();
  }

  std::shared_ptr<RenderTarget> getRenderTarget() const override {
    return target->getRenderTarget();
  }

 private:
  std::shared_ptr<RenderTargetProxy> target;
};

struct TargetRequestTask final {
  std::shared_ptr<RenderTargetProxy> input = nullptr;

  void prepare(ResourceAllocator* resources) {
    resources->acquire(input);
  }
};
}  // namespace

TGFX_TEST(ResourceAllocatorTest, ResourcePreparationDistinguishesForwardedTargets) {
  ContextScope scope;
  auto context = scope.getContext();
  ASSERT_NE(context, nullptr);
  auto targetA = RenderTargetProxy::Make(context, 8, 8, false);
  auto targetB = RenderTargetProxy::Make(context, 8, 8, false);
  ASSERT_TRUE(targetA && targetB);
  // Both textures have two batch references. Only A's wrapper is also held by the caller.
  auto retained = std::make_shared<ForwardingRenderTargetProxy>(targetA);
  TargetRequestTask tasks[] = {{retained},
                               {std::make_shared<ForwardingRenderTargetProxy>(targetB)},
                               {std::move(targetA)},
                               {std::move(targetB)}};
  ResourceAllocator resources;
  for (auto& task : tasks) {
    resources.prepareTask(&task);
  }

  ASSERT_EQ(resources.intervals.size(), 2u);
  EXPECT_EQ(resources.intervals[0].proxy.lock(), tasks[2].input->asTextureProxy());
  EXPECT_EQ(resources.intervals[0].start, 0u);
  EXPECT_EQ(resources.intervals[0].end, 2u);
  EXPECT_FALSE(resources.intervals[0].canShare());
  EXPECT_EQ(resources.intervals[1].proxy.lock(), tasks[3].input->asTextureProxy());
  EXPECT_EQ(resources.intervals[1].start, 1u);
  EXPECT_EQ(resources.intervals[1].end, 3u);
  EXPECT_TRUE(resources.intervals[1].canShare());
}
#endif

}  // namespace tgfx
