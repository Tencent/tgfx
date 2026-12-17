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
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include "gpu/CoordTransform.h"
#include "gpu/processors/FragmentProcessor.h"
#include "tgfx/core/BlendMode.h"

namespace tgfx {

/**
 * Composites a source image with an overlay shader in one processor, evaluating both children once.
 * The overlay is clipped by the source alpha with SrcIn and then blended over the source with the
 * configured blend mode.
 */
class OverlayCompositeFragmentProcessor : public FragmentProcessor {
 public:
  /**
   * When outerTransform is provided, this processor declares the source child's transformed
   * coordinate space as its own; outerTransform must match the source child's transformed
   * coordinate space. Parent coord offsets are then applied consistently to both the source child
   * and the overlay child, including their different coordinate transforms.
   */
  static PlacementPtr<OverlayCompositeFragmentProcessor> Make(
      BlockAllocator* allocator, PlacementPtr<FragmentProcessor> source,
      PlacementPtr<FragmentProcessor> overlay, BlendMode blendMode,
      const CoordTransform* outerTransform = nullptr);

  std::string name() const override {
    return "OverlayCompositeFragmentProcessor";
  }

  void onComputeProcessorKey(BytesKey* bytesKey) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  OverlayCompositeFragmentProcessor(PlacementPtr<FragmentProcessor> source,
                                    PlacementPtr<FragmentProcessor> overlay, BlendMode blendMode,
                                    const CoordTransform* outerTransform);

  BlendMode blendMode = BlendMode::SrcOver;
  CoordTransform outerTransform = {};
};

}  // namespace tgfx
