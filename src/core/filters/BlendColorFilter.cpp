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

#include "BlendColorFilter.h"
#include "core/utils/Types.h"
#include "gpu/processors/XfermodeFragmentProcessor.h"
#include "tgfx/core/BytesKey.h"

namespace tgfx {
std::shared_ptr<ColorFilter> ColorFilter::Blend(BlendMode mode,
                                                std::shared_ptr<ColorFilter> dstFilter,
                                                std::shared_ptr<ColorFilter> srcFilter) {
  switch (mode) {
    case BlendMode::Clear:
      return Blend(Color::Transparent(), BlendMode::Src);
    case BlendMode::Dst:
      return dstFilter;
    case BlendMode::Src:
      return srcFilter;
    default:
      break;
  }
  if (!dstFilter || !srcFilter) {
    return nullptr;
  }
  return std::make_shared<BlendColorFilter>(mode, std::move(dstFilter), std::move(srcFilter));
}

bool BlendColorFilter::isAlphaUnchanged() const {
  return (mode == BlendMode::SrcATop && dst->isAlphaUnchanged()) ||
         (mode == BlendMode::DstATop && src->isAlphaUnchanged());
}

bool BlendColorFilter::affectsTransparentBlack() const {
  switch (mode) {
    case BlendMode::SrcIn:
    case BlendMode::DstIn:
    case BlendMode::Modulate:
      return dst->affectsTransparentBlack() && src->affectsTransparentBlack();
    case BlendMode::SrcOut:
    case BlendMode::DstATop:
      return src->affectsTransparentBlack();
    case BlendMode::DstOut:
    case BlendMode::SrcATop:
      return dst->affectsTransparentBlack();
    default:
      return dst->affectsTransparentBlack() || src->affectsTransparentBlack();
  }
}

bool BlendColorFilter::isEqual(const ColorFilter* colorFilter) const {
  if (Types::Get(colorFilter) != Types::ColorFilterType::BlendFilters) {
    return false;
  }
  auto other = static_cast<const BlendColorFilter*>(colorFilter);
  return mode == other->mode && dst->isEqual(other->dst.get()) && src->isEqual(other->src.get());
}

bool BlendColorFilter::writeKey(BytesKey* key) const {
  key->write(static_cast<uint32_t>(type()));
  key->write(static_cast<uint32_t>(mode));
  return dst->writeKey(key) && src->writeKey(key);
}

PlacementPtr<FragmentProcessor> BlendColorFilter::asFragmentProcessor(
    Context* context, const std::shared_ptr<ColorSpace>& dstColorSpace) const {
  auto dstFP = dst->asFragmentProcessor(context, dstColorSpace);
  auto srcFP = src->asFragmentProcessor(context, dstColorSpace);
  return XfermodeFragmentProcessor::MakeWithSharedInput(context->drawingAllocator(), mode,
                                                        std::move(srcFP), std::move(dstFP));
}
}  // namespace tgfx
