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
#include "gpu/emit/UniformStruct.h"
#include "gpu/processors/FragmentProcessor.h"

namespace tgfx {
class LumaFragmentProcessor : public FragmentProcessor {
 public:
  friend class BlockAllocator;
  DEFINE_PROCESSOR_CLASS_ID
  Value<Float4> emitCode(ShaderCtx& ctx) const override;
  static PlacementPtr<FragmentProcessor> Make(BlockAllocator* allocator,
                                              std::shared_ptr<ColorSpace> colorSpace = nullptr);

  static PlacementPtr<FragmentProcessor> Make(BlockAllocator* allocator, float kr, float kg,
                                              float kb);

  std::string name() const override {
    return "LumaFragmentProcessor";
  }

  /** The luminance coefficients the processor was built with. */
  float getKr() const {
    return _lumaFactor.kr;
  }

  float getKg() const {
    return _lumaFactor.kg;
  }

  float getKb() const {
    return _lumaFactor.kb;
  }

 protected:
  LumaFragmentProcessor(std::shared_ptr<ColorSpace> colorSpace);

  LumaFragmentProcessor(float kr, float kg, float kb);

  struct LumaFactor {
    /** default ITU-R Recommendation BT.709 at http://www.itu.int/rec/R-REC-BT.709/ .*/
    float kr = 0.2126f;
    float kg = 0.7152f;
    float kb = 0.0722f;
  };

  std::shared_ptr<ColorSpace> _colorSpace = nullptr;
  LumaFactor _lumaFactor;

 private:
  static LumaFactor AcquireLumaFactorFromColorSpace(const ColorMatrix33& matrix);

 protected:
  void onSetData(UniformData*, UniformData*) const override;

 private:
  /// The uniform table: each field is spelled once, and its name is the uniform the IR registers.
  /// The list order is the std140 block layout.
  // clang-format off
  TGFX_UNIFORM_STRUCT(FParameters,
                      (Float1, kr),
                      (Float1, kg),
                      (Float1, kb))
  // clang-format on
};
}  // namespace tgfx
