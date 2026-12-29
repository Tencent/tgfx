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

#pragma once

#include <utility>
#include "tgfx/core/ColorFilter.h"

namespace tgfx {
class BlendColorFilter final : public ColorFilter {
 public:
  BlendColorFilter(BlendMode mode, std::shared_ptr<ColorFilter> dst,
                   std::shared_ptr<ColorFilter> src)
      : mode(mode), dst(std::move(dst)), src(std::move(src)) {
  }

  bool isAlphaUnchanged() const override;

  BlendMode mode;
  std::shared_ptr<ColorFilter> dst;
  std::shared_ptr<ColorFilter> src;

 protected:
  Type type() const override {
    return Type::BlendFilters;
  }

  bool affectsTransparentBlack() const override;

  bool isEqual(const ColorFilter* colorFilter) const override;

  bool writeKey(BytesKey* key) const override;

 private:
  PlacementPtr<FragmentProcessor> asFragmentProcessor(
      Context* context, const std::shared_ptr<ColorSpace>& dstColorSpace) const override;
};
}  // namespace tgfx
