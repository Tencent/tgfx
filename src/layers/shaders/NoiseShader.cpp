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

#include "NoiseShader.h"
#include <utility>
#include "core/shaders/CustomShader.h"
#include "core/utils/ColorHelper.h"
#include "core/utils/ContentKey.h"
#include "core/utils/Types.h"
#include "gpu/processors/AlphaThresholdFragmentProcessor.h"
#include "gpu/processors/ColorMatrixFragmentProcessor.h"
#include "gpu/processors/ConstColorProcessor.h"
#include "gpu/processors/XfermodeFragmentProcessor.h"
#include "layers/NoiseDensityUtils.h"

namespace tgfx {
namespace {
// Rotates the noise lattice against the pixel grid. Without it, pixel centers land on lattice
// points whenever 1 / (size * scale) is an integer, which makes gradient noise evaluate to a
// constant and the whole layer vanish after density banding. The angle is fixed in content space,
// so the pattern keeps the same orientation at every zoom level.
static constexpr float NOISE_LATTICE_ROTATION = 37.0f;

using FP = FragmentProcessor;
using Xfer = XfermodeFragmentProcessor;

PlacementPtr<FP> MakeBand(BlockAllocator* allocator, NoiseBand band) {
  // A zero lower bound includes black. AlphaThreshold would discard a zero input alpha.
  PlacementPtr<FP> lower;
  if (band.first == 0) {
    lower = ConstColorProcessor::Make(allocator, PMColor::Black(), InputMode::Ignore);
  } else {
    lower = AlphaThresholdFragmentProcessor::Make(allocator, band.first);
  }
  auto upper = AlphaThresholdFragmentProcessor::Make(allocator, band.second);
  return Xfer::MakeWithSharedInput(allocator, BlendMode::DstOut, std::move(upper),
                                   std::move(lower));
}

PlacementPtr<FP> MakeColorBand(BlockAllocator* allocator, NoiseBand band, PMColor color) {
  auto fill = ConstColorProcessor::Make(allocator, color, InputMode::ModulateA);
  return FP::Compose(allocator, MakeBand(allocator, band), std::move(fill));
}

class NoiseShader final : public CustomShader {
 public:
  DEFINE_CUSTOM_SHADER_CLASS_ID

  static std::shared_ptr<Shader> Make(float frequency, float seed, const NoisePaint& paint) {
    auto noise = Shader::MakeFractalNoise(frequency, frequency, 3, seed);
    if (!noise || paint.mode == NoisePaintMode::Raw) {
      return noise;
    }
    auto shader =
        std::shared_ptr<NoiseShader>(new NoiseShader(std::move(noise), frequency, seed, paint));
    shader->weakThis = shader;
    return shader;
  }

 protected:
  bool isEqual(const Shader* shader) const override {
    if (Types::Get(shader) != Type::Custom ||
        static_cast<const CustomShader*>(shader)->classID() != ClassID()) {
      return false;
    }
    auto other = static_cast<const NoiseShader*>(shader);
    return mode == other->mode && frequency == other->frequency && seed == other->seed &&
           dark == other->dark && bright == other->bright && firstColor == other->firstColor &&
           secondColor == other->secondColor && opacity == other->opacity;
  }

  bool writeParameters(BytesKey* key) const override {
    key->write(static_cast<uint32_t>(mode));
    WriteKeyFloat(key, frequency);
    WriteKeyFloat(key, seed);
    WriteKeyFloat(key, dark.first);
    WriteKeyFloat(key, dark.second);
    WriteKeyFloat(key, bright.first);
    WriteKeyFloat(key, bright.second);
    WriteKeyColor(key, firstColor);
    WriteKeyColor(key, secondColor);
    WriteKeyFloat(key, opacity);
    return true;
  }

  PlacementPtr<FP> asFragmentProcessor(
      const FPArgs& args, const Matrix* uvMatrix,
      const std::shared_ptr<ColorSpace>& dstColorSpace) const override {
    auto sample = FP::Make(noise, args, uvMatrix, dstColorSpace);
    if (!sample) {
      return nullptr;
    }
    auto allocator = args.context->drawingAllocator();
    auto luma = ColorMatrixFragmentProcessor::Make(allocator, NoiseLumaMatrix());
    PlacementPtr<FP> overlay;
    if (mode == NoisePaintMode::Multi) {
      auto mask = FP::Compose(allocator, std::move(luma), MakeBand(allocator, dark));
      auto contrast = ColorMatrixFragmentProcessor::Make(allocator, NoiseContrastMatrix());
      auto masked = Xfer::MakeWithSharedInput(allocator, BlendMode::DstIn, std::move(mask),
                                              std::move(contrast));
      auto alpha = ColorMatrixFragmentProcessor::Make(allocator, NoiseAlphaMatrix(opacity));
      overlay = FP::Compose(allocator, std::move(masked), std::move(alpha));
    } else {
      auto colors = MakeColorBand(allocator, dark, ToPMColor(firstColor, dstColorSpace));
      if (mode == NoisePaintMode::Duo) {
        auto top = MakeColorBand(allocator, bright, ToPMColor(secondColor, dstColorSpace));
        colors = Xfer::MakeWithSharedInput(allocator, BlendMode::SrcOver, std::move(top),
                                           std::move(colors));
      }
      overlay = FP::Compose(allocator, std::move(luma), std::move(colors));
    }
    auto result = FP::Compose(allocator, std::move(sample), std::move(overlay));
    return FP::MulChildByInputAlpha(allocator, std::move(result));
  }

 private:
  NoiseShader(std::shared_ptr<Shader> noise, float frequency, float seed, const NoisePaint& paint)
      : CustomShader(ClassID()), noise(std::move(noise)), frequency(frequency), seed(seed),
        mode(paint.mode), dark(ComputeDarkBand(paint.density)), firstColor(paint.firstColor),
        secondColor(paint.secondColor), opacity(paint.opacity) {
    if (mode == NoisePaintMode::Duo) {
      bright = ComputeBrightBand(paint.density);
    }
  }

  std::shared_ptr<Shader> noise;
  float frequency;
  float seed;
  NoisePaintMode mode;
  NoiseBand dark;
  NoiseBand bright = {};
  Color firstColor;
  Color secondColor;
  float opacity;
};
}  // namespace

std::shared_ptr<Shader> MakeNoiseShader(float size, float scale, float seed,
                                        const NoisePaint& paint) {
  auto shader = NoiseShader::Make(1.0f / (size * scale), seed, paint);
  return shader ? shader->makeWithMatrix(Matrix::MakeRotate(NOISE_LATTICE_ROTATION)) : nullptr;
}
}  // namespace tgfx
