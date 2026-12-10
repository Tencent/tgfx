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
//  license is distributed on an "AS IS" basis, without warranties or conditions of any kind,
//  either express or implied. See the License for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "gpu/RasterizationUtils.h"
#include <algorithm>
#include <cmath>
#include "gpu/DrawingManager.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {

std::shared_ptr<TextureProxy> RasterizeFragmentProcessor(
    const TPArgs& args, const Rect& renderBounds, bool alphaOnly,
    const RasterizedFragmentProcessorFactory& makeProcessor) {
  if (args.context == nullptr || !std::isfinite(renderBounds.width()) ||
      !std::isfinite(renderBounds.height()) || renderBounds.width() <= 0.0f ||
      renderBounds.height() <= 0.0f || makeProcessor == nullptr) {
    return nullptr;
  }
  auto drawScale = std::isfinite(args.drawScale) && args.drawScale > 0.0f ? args.drawScale : 1.0f;
  auto scaledBounds = renderBounds;
  if (drawScale < 1.0f) {
    scaledBounds.scale(drawScale, drawScale);
  }
  scaledBounds.roundOut();
  auto width = static_cast<int>(scaledBounds.width());
  auto height = static_cast<int>(scaledBounds.height());
  if (width <= 0 || height <= 0) {
    return nullptr;
  }
  auto textureLimit = args.context->gpu()->limits()->maxTextureDimension2D;
  if (width > textureLimit || height > textureLimit) {
    auto limitScale = std::min(static_cast<float>(textureLimit) / static_cast<float>(width),
                               static_cast<float>(textureLimit) / static_cast<float>(height));
    width = std::clamp(static_cast<int>(std::lround(static_cast<float>(width) * limitScale)), 1,
                       textureLimit);
    height = std::clamp(static_cast<int>(std::lround(static_cast<float>(height) * limitScale)), 1,
                        textureLimit);
  }
  auto scaleX = static_cast<float>(width) / renderBounds.width();
  auto scaleY = static_cast<float>(height) / renderBounds.height();
  auto renderTarget =
      RenderTargetProxy::Make(args.context, width, height, alphaOnly, 1, args.mipmapped,
                              ImageOrigin::TopLeft, args.backingFit);
  if (renderTarget == nullptr) {
    return nullptr;
  }
  FPArgs fpArgs(args.context, args.renderFlags, Rect::MakeWH(width, height),
                std::max(scaleX, scaleY));
  Matrix sourceMatrix = Matrix::MakeTrans(renderBounds.left, renderBounds.top);
  sourceMatrix.preScale(1.0f / scaleX, 1.0f / scaleY);
  auto processor = makeProcessor(fpArgs, sourceMatrix, scaleX, scaleY);
  if (processor == nullptr) {
    return nullptr;
  }
  if (!args.context->drawingManager()->fillRTWithFP(renderTarget, std::move(processor),
                                                    args.renderFlags)) {
    return nullptr;
  }
  return renderTarget->asTextureProxy();
}

}  // namespace tgfx
