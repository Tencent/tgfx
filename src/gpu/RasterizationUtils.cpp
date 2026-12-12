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

namespace tgfx {

std::shared_ptr<TextureProxy> RasterizeFragmentProcessor(
    const TPArgs& args, const Rect& renderBounds, bool alphaOnly,
    const RasterizedFragmentProcessorFactory& makeProcessor) {
  if (args.context == nullptr || !std::isfinite(renderBounds.width()) ||
      !std::isfinite(renderBounds.height()) || renderBounds.width() <= 0.0f ||
      renderBounds.height() <= 0.0f || makeProcessor == nullptr) {
    return nullptr;
  }
  auto drawScaleX =
      std::isfinite(args.drawScaleX) && args.drawScaleX > 0.0f ? args.drawScaleX : 1.0f;
  auto drawScaleY =
      std::isfinite(args.drawScaleY) && args.drawScaleY > 0.0f ? args.drawScaleY : 1.0f;
  auto scaledBounds = renderBounds;
  scaledBounds.scale(std::min(drawScaleX, 1.0f), std::min(drawScaleY, 1.0f));
  scaledBounds.roundOut();
  auto width = static_cast<int>(scaledBounds.width());
  auto height = static_cast<int>(scaledBounds.height());
  if (width <= 0 || height <= 0) {
    return nullptr;
  }
  auto scaleX = static_cast<float>(width) / renderBounds.width();
  auto scaleY = static_cast<float>(height) / renderBounds.height();
  auto renderTarget =
      RenderTargetProxy::Make(args.context, width, height, alphaOnly, 1, args.mipmapped,
                              ImageOrigin::TopLeft, args.backingFit);
  if (renderTarget == nullptr) {
    return nullptr;
  }
  FPArgs fpArgs(args.context, args.renderFlags, Rect::MakeWH(width, height), scaleX, scaleY);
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
