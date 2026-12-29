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

#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {

enum class GlassUDFBlurDirection { Horizontal, Vertical };

/**
 * @description Blurs alpha coverage with a tent kernel in a single pass and writes the refraction
 * field into RGB of an RGBA8 target with 24-bit precision.
 */
class GlassUDFTentBlurFragmentProcessor : public FragmentProcessor {
 public:
  /**
   * @description Creates the processor.
   * @param radius The tent radius in destination texel units.
   * @param inputIsPacked True when the source already produces this processor's own layout, which
   * is the case for the second (vertical) pass.
   */
  static PlacementPtr<FragmentProcessor> Make(BlockAllocator* allocator,
                                              PlacementPtr<FragmentProcessor> source, float radius,
                                              GlassUDFBlurDirection direction, int maxRadius,
                                              bool inputIsPacked);

  std::string name() const override {
    return "GlassUDFTentBlurFragmentProcessor";
  }

  void emitCode(EmitArgs& args) const override;

 protected:
  DEFINE_PROCESSOR_CLASS_ID

  GlassUDFTentBlurFragmentProcessor(PlacementPtr<FragmentProcessor> source, float radius,
                                    GlassUDFBlurDirection direction, int maxRadius,
                                    bool inputIsPacked);

  void onComputeProcessorKey(BytesKey* key) const override;

  void onSetData(UniformData* vertexUniformData, UniformData* fragmentUniformData) const override;

  void emitTentLoop(EmitArgs& args, const std::string& radiusName) const;

  float radius = 0.0f;
  GlassUDFBlurDirection direction = GlassUDFBlurDirection::Horizontal;
  int maxRadius = 64;
  bool inputIsPacked = false;

  friend class BlockAllocator;
};

}  // namespace tgfx
