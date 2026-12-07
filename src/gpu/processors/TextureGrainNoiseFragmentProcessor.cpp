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

#include "gpu/processors/TextureGrainNoiseFragmentProcessor.h"
#include "GeneratedOps.gen.h"
#include "core/utils/TextureGrainNoise.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/emit/UniformStruct.h"
#include "gpu/resources/Resource.h"

namespace tgfx {

namespace {

TGFX_UNIFORM_STRUCT(FParameters, (Float4, Common), (Float2, Geometry), (Float1, PixelsPerLocalUnit),
                    (Float4, Offsets01), (Float4, Offsets2))

}  // namespace

TextureGrainNoiseFragmentProcessor::TextureGrainNoiseFragmentProcessor(
    std::shared_ptr<TextureView> gradientView, const TextureGrainParams& params,
    const Matrix& coordMatrix)
    : FragmentProcessor(ClassID()), gradientView(std::move(gradientView)), params(params),
      coordTransform(coordMatrix) {
  addCoordTransform(&coordTransform);
}

void TextureGrainNoiseFragmentProcessor::onComputeProcessorKey(BytesKey* bytesKey) const {
  bytesKey->write(coordTransform.matrix.hasPerspective() ? 1U : 0U);
}

size_t TextureGrainNoiseFragmentProcessor::onCountTextureSamplers() const {
  return gradientView == nullptr ? 0 : 1;
}

std::shared_ptr<Texture> TextureGrainNoiseFragmentProcessor::onTextureAt(size_t index) const {
  return index == 0 && gradientView != nullptr ? gradientView->getTexture() : nullptr;
}

SamplerState TextureGrainNoiseFragmentProcessor::onSamplerStateAt(size_t index) const {
  return index == 0 ? SamplerState(TileMode::Repeat, TileMode::Repeat, FilterMode::Nearest)
                    : SamplerState();
}

namespace {

std::shared_ptr<TextureView> GetTextureGrainGradientView(Context* context) {
  static const UniqueKey GradientViewKey = UniqueKey::Make();
  auto gradientView = Resource::Find<TextureView>(context, GradientViewKey);
  if (gradientView != nullptr) {
    return gradientView;
  }
  const auto& table = TextureGrainGradientTable();
  gradientView =
      TextureView::MakeRGBA(context, TextureGrainTableSize, TextureGrainTableSize, table.data(),
                            static_cast<size_t>(TextureGrainTableSize) * 4);
  if (gradientView != nullptr) {
    gradientView->assignUniqueKey(GradientViewKey);
  }
  return gradientView;
}

}  // namespace

PlacementPtr<TextureGrainNoiseFragmentProcessor> TextureGrainNoiseFragmentProcessor::Make(
    BlockAllocator* allocator, Context* context, const TextureGrainParams& params,
    const Matrix& coordMatrix) {
  if (allocator == nullptr || context == nullptr) {
    return nullptr;
  }
  auto gradientView = GetTextureGrainGradientView(context);
  if (gradientView == nullptr) {
    return nullptr;
  }
  return allocator->make<TextureGrainNoiseFragmentProcessor>(std::move(gradientView), params,
                                                             coordMatrix);
}

void TextureGrainNoiseFragmentProcessor::emitCode(EmitArgs& args) const {
  auto& e = args.emit;
  auto* ir = e.ir;
  auto p = FParameters::declare(ir);

  // The three noise operators read the gradient table, so the sampler travels through their
  // parameters rather than living in the emitted function bodies.
  const auto sampler = e.sampler(0);
  const auto localPoint = e.perspCoord(0) / p.PixelsPerLocalUnit;
  const auto point = (localPoint - p.Geometry) * p.Common.xy();
  const auto value = TextureGrainFBMOp::Emit(ir, sampler, point, p.Offsets01.xy(), p.Offsets01.zw(),
                                             p.Offsets2.xy());
  e.out(e.vec4(value.x(), value.y(), e.zero().x(), e.one().x()));
}

void TextureGrainNoiseFragmentProcessor::onSetData(UniformData*,
                                                   UniformData* fragmentUniformData) const {
  FParameters p = {};
  p.Common = {params.frequencyX, params.frequencyY, 0.0f, 0.0f};
  p.Geometry = {params.nodeCenter.x, params.nodeCenter.y};
  p.PixelsPerLocalUnit = params.pixelsPerLocalUnit;
  auto offset0 = TextureGrainSeedOffset(params.seed, 0);
  auto offset1 = TextureGrainSeedOffset(params.seed, 1);
  auto offset2 = TextureGrainSeedOffset(params.seed, 2);
  p.Offsets01 = {offset0.x, offset0.y, offset1.x, offset1.y};
  p.Offsets2 = {offset2.x, offset2.y, 0.0f, 0.0f};
  p.upload(fragmentUniformData);
}

}  // namespace tgfx
