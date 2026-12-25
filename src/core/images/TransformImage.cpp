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

#include "TransformImage.h"
#include "core/utils/AddressOf.h"
#include "core/utils/UniqueID.h"
#include "gpu/DrawingManager.h"
#include "gpu/TPArgs.h"
#include "gpu/processors/FragmentProcessor.h"
#include "gpu/proxies/RenderTargetProxy.h"
#include "gpu/resources/ResourceKey.h"
#include "tgfx/core/BytesKey.h"

namespace tgfx {
TransformImage::TransformImage(std::shared_ptr<Image> source) : source(std::move(source)) {
}

std::shared_ptr<TextureProxy> TransformImage::lockTextureProxy(const TPArgs& args) const {
  return lockTextureProxySubset(args, Rect::MakeWH(width(), height()));
}

std::shared_ptr<TextureProxy> TransformImage::lockTextureProxySubset(
    const TPArgs& args, const Rect& drawRect, const SamplingOptions& samplingOptions) const {
  auto rect = drawRect;
  if (args.drawScale < 1.0) {
    rect.scale(args.drawScale, args.drawScale);
  }
  rect.round();
  auto renderTarget = RenderTargetProxy::Make(
      args.context, static_cast<int>(rect.width()), static_cast<int>(rect.height()), isAlphaOnly(),
      1, args.mipmapped, ImageOrigin::TopLeft, args.backingFit);
  if (renderTarget == nullptr) {
    return nullptr;
  }
  auto uvMatrix =
      Matrix::MakeScale(drawRect.width() / rect.width(), drawRect.height() / rect.height());
  uvMatrix.postTranslate(drawRect.left, drawRect.top);
  auto sourceMatrix = concatUVMatrix(&uvMatrix);
  FPArgs fpArgs(args.context, args.renderFlags, Rect::MakeWH(rect.width(), rect.height()),
                1.0f / sourceMatrix->getMinScale());
  auto processor = FragmentProcessor::Make(source, fpArgs, samplingOptions, SrcRectConstraint::Fast,
                                           AddressOf(sourceMatrix));
  auto drawingManager = args.context->drawingManager();
  if (!drawingManager->fillRTWithFP(renderTarget, std::move(processor), args.renderFlags)) {
    return nullptr;
  }
  return renderTarget->asTextureProxy();
}

std::shared_ptr<Image> TransformImage::onMakeDecoded(Context* context, bool tryHardware) const {
  auto newSource = source->onMakeDecoded(context, tryHardware);
  if (newSource == nullptr) {
    return nullptr;
  }
  return onCloneWith(std::move(newSource));
}

std::shared_ptr<Image> TransformImage::onMakeMipmapped(bool enabled) const {
  auto newSource = source->makeMipmapped(enabled);
  if (newSource == nullptr) {
    return nullptr;
  }
  return onCloneWith(std::move(newSource));
}

UniqueKey TransformImage::getRasterizedKey() const {
  return getRasterizedKey(1.0f);
}

UniqueKey TransformImage::getRasterizedKey(float drawScale) const {
  static const auto TransformTag = UniqueID::Next();
  // Match lockTextureProxySubset's conversion from destination pixels to source texels.
  if (type() == Type::Scaled) {
    auto uv = Matrix::MakeScale(1.0f / drawScale);
    auto sourceMatrix = concatUVMatrix(&uv);
    drawScale = 1.0f / sourceMatrix->getMinScale();
  } else if (type() == Type::RGBAAA) {
    drawScale = 1.0f;
  }
  auto sourceKey = source->getRasterizedKey(drawScale);
  if (sourceKey.empty()) {
    return {};
  }
  // A PictureImage and its rasterized wrapper can have the same key but sample differently.
  BytesKey fields(20);
  fields.write(TransformTag);
  fields.write(static_cast<uint32_t>(type()));
  fields.write(static_cast<uint32_t>(source->type()));
  if (!writeTransformKey(&fields)) {
    return {};
  }
  auto key = UniqueKey::Append(sourceKey, fields.data(), fields.size());
  if (key == sourceKey) {
    return {};
  }
  return key;
}
}  // namespace tgfx
