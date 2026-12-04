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

#include "PixelImage.h"
#include "gpu/DrawingManager.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/TextureEffect.h"
#include "gpu/processors/TiledTextureEffect.h"
#include "gpu/proxies/RenderTargetProxy.h"

namespace tgfx {

PlacementPtr<FragmentProcessor> MakeTextureFragmentProcessor(
    const FPArgs& args, std::shared_ptr<TextureProxy> textureProxy,
    const SamplingArgs& samplingArgs, const Matrix* uvMatrix, bool isYUV, bool forceAsMask) {
  if (!isYUV) {
    auto textureView = textureProxy->getTextureView();
    isYUV = textureView != nullptr && textureView->isYUV();
  }
  if (isYUV &&
      (samplingArgs.tileModeX != TileMode::Clamp || samplingArgs.tileModeY != TileMode::Clamp)) {
    // TiledTextureEffect samples a single plane. Decode the Y/U/V planes into RGBA, then apply the
    // requested non-clamp tile mode to that texture.
    auto renderTarget =
        RenderTargetProxy::Make(args.context, textureProxy->width(), textureProxy->height(), false,
                                1, false, ImageOrigin::TopLeft, BackingFit::Exact);
    if (renderTarget == nullptr) {
      return nullptr;
    }
    auto clampArgs = samplingArgs;
    clampArgs.tileModeX = TileMode::Clamp;
    clampArgs.tileModeY = TileMode::Clamp;
    auto sourceProcessor =
        TextureEffect::Make(args.context->drawingAllocator(), textureProxy, clampArgs);
    if (sourceProcessor == nullptr ||
        !args.context->drawingManager()->fillRTWithFP(renderTarget, std::move(sourceProcessor),
                                                      args.renderFlags)) {
      return nullptr;
    }
    textureProxy = renderTarget->asTextureProxy();
  }
  auto allocator = args.context->drawingAllocator();
  return TiledTextureEffect::Make(allocator, std::move(textureProxy), samplingArgs, uvMatrix,
                                  forceAsMask);
}

PlacementPtr<FragmentProcessor> PixelImage::asFragmentProcessor(const FPArgs& args,
                                                                const SamplingArgs& samplingArgs,
                                                                const Matrix* uvMatrix) const {
  auto mipmapped = hasMipmaps() && samplingArgs.sampling.mipmapMode != MipmapMode::None;
  TPArgs tpArgs(args.context, args.renderFlags, mipmapped, args.drawScale, BackingFit::Approx);
  auto textureProxy = lockTextureProxy(tpArgs);
  if (textureProxy == nullptr) {
    return nullptr;
  }
  auto fpMatrix =
      Matrix::MakeScale(static_cast<float>(textureProxy->width()) / static_cast<float>(width()),
                        static_cast<float>(textureProxy->height()) / static_cast<float>(height()));
  if (uvMatrix) {
    fpMatrix.preConcat(*uvMatrix);
  }
  return MakeTextureFragmentProcessor(args, std::move(textureProxy), samplingArgs, &fpMatrix,
                                      isYUV(), isAlphaOnly());
}
}  // namespace tgfx
