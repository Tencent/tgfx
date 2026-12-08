/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {
class DiamondGradientLayout : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  static PlacementPtr<DiamondGradientLayout> Make(BlockAllocator* allocator, Matrix matrix);

  std::string name() const override {
    return "DiamondGradientLayout";
  }

  // Public so the typed dispatch (IsProcessor<T>) works outside the class, matching Conic.
  DEFINE_PROCESSOR_CLASS_ID

 protected:
  explicit DiamondGradientLayout(Matrix matrix);

  CoordTransform coordTransform;

 public:
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
};
}  // namespace tgfx
