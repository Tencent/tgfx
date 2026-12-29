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

#include "gpu/processors/FragmentProcessor.h"
#include "ComposeFragmentProcessor.h"
#include "core/utils/Log.h"
#include "gpu/ProgramInfo.h"
#include "gpu/processors/XfermodeFragmentProcessor.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/Shader.h"

namespace tgfx {
namespace {

bool IsImageRasterizable(const Image& image, const SamplingArgs& samplingArgs,
                         const Matrix* uvMatrix) {
  if (image.isAlphaOnly() || samplingArgs.constraint == SrcRectConstraint::Strict ||
      samplingArgs.tileModeX != TileMode::Clamp || samplingArgs.tileModeY != TileMode::Clamp ||
      (uvMatrix != nullptr && uvMatrix->hasPerspective())) {
    return false;
  }
  const bool mipmapped = image.hasMipmaps() && samplingArgs.sampling.mipmapMode != MipmapMode::None;
  return !mipmapped;
}

}  // namespace

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(std::shared_ptr<Image> image,
                                                        const FPArgs& args,
                                                        const SamplingOptions& sampling,
                                                        SrcRectConstraint constraint,
                                                        const Matrix* uvMatrix) {
  SamplingArgs samplingArgs = SamplingArgs(TileMode::Clamp, TileMode::Clamp, sampling, constraint);
  return Make(std::move(image), args, samplingArgs, uvMatrix);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(
    std::shared_ptr<Image> image, const FPArgs& args, TileMode tileModeX, TileMode tileModeY,
    const SamplingOptions& sampling, SrcRectConstraint constraint, const Matrix* uvMatrix) {
  SamplingArgs samplingArgs = SamplingArgs(tileModeX, tileModeY, sampling, constraint);
  return Make(std::move(image), args, samplingArgs, uvMatrix);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(std::shared_ptr<Image> image,
                                                        const FPArgs& args,
                                                        const SamplingArgs& samplingArgs,
                                                        const Matrix* uvMatrix) {
  DEBUG_ASSERT(image != nullptr);
  auto processor = image->asFragmentProcessor(args, samplingArgs, uvMatrix);
  if (processor != nullptr && processor->getImageSamplingInfo() == nullptr &&
      processor->estimatedTotalTextureSamplers() > 1) {
    ImageSamplingInfo info;
    info.imageSize = ISize::Make(image->width(), image->height());
    info.canRasterize = IsImageRasterizable(*image, samplingArgs, uvMatrix);
    info.drawRect = args.drawRect;
    if (uvMatrix != nullptr) {
      info.uvMatrix = *uvMatrix;
    }
    info.sampling = samplingArgs.sampling;
    info.renderFlags = args.renderFlags;
    processor->setImageSamplingInfo(info);
  }
  return processor;
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(
    std::shared_ptr<Shader> shader, const FPArgs& args, const Matrix* uvMatrix,
    const std::shared_ptr<ColorSpace>& dstColorSpace) {
  DEBUG_ASSERT(shader != nullptr);
  return shader->asFragmentProcessor(args, uvMatrix, dstColorSpace);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::MulChildByInputAlpha(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> child) {
  if (child == nullptr) {
    return nullptr;
  }
  return XfermodeFragmentProcessor::MakeFromDstProcessor(allocator, std::move(child),
                                                         BlendMode::DstIn);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::MulInputByChildAlpha(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> child, bool inverted) {
  if (child == nullptr) {
    return nullptr;
  }
  return XfermodeFragmentProcessor::MakeFromDstProcessor(
      allocator, std::move(child), inverted ? BlendMode::SrcOut : BlendMode::SrcIn);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Compose(BlockAllocator* allocator,
                                                           PlacementPtr<FragmentProcessor> first,
                                                           PlacementPtr<FragmentProcessor> second) {
  return ComposeFragmentProcessor::Make(allocator, std::move(first), std::move(second));
}

void FragmentProcessor::prepare(ResourceAllocator* resources) {
  onPrepareResources(resources);
  for (const auto& childProcessor : childProcessors) {
    if (childProcessor) {
      childProcessor->prepare(resources);
    }
  }
}

void FragmentProcessor::computeProcessorKey(Context* context, BytesKey* bytesKey) const {
  bytesKey->write(classID());
  onComputeProcessorKey(bytesKey);
  // Three facts below shape the emitted code but no subclass field names them, so each count is
  // written before the entries it frames: two trees listing the same processors in the same
  // pre-order differ in their coordinate transforms, their samplers or their child boundaries
  // without changing any node's own key.
  bytesKey->write(static_cast<uint32_t>(coordTransforms.size()));
  for (const auto& coordTransform : coordTransforms) {
    bytesKey->write(coordTransform->computeKey());
  }
  const auto textureSamplerCount = onCountTextureSamplers();
  bytesKey->write(static_cast<uint32_t>(textureSamplerCount));
  for (size_t i = 0; i < textureSamplerCount; ++i) {
    auto texture = textureAt(i);
    if (texture != nullptr) {
      TextureView::ComputeTextureKey(texture, bytesKey);
    }
  }
  bytesKey->write(static_cast<uint32_t>(childProcessors.size()));
  for (const auto& childProcessor : childProcessors) {
    childProcessor->computeProcessorKey(context, bytesKey);
  }
}

size_t FragmentProcessor::registerChildProcessor(PlacementPtr<FragmentProcessor> child) {
  auto index = childProcessors.size();
  childSamplerCount += child->estimatedTotalTextureSamplers();
  childProcessors.push_back(std::move(child));
  return index;
}

size_t FragmentProcessor::recomputeChildSamplers() {
  childSamplerCount = 0;
  for (auto& child : childProcessors) {
    if (child) {
      childSamplerCount += child->recomputeChildSamplers();
    }
  }
  return estimatedTotalTextureSamplers();
}

FragmentProcessor::Iter::Iter(const ProgramInfo* programInfo) {
  for (auto i = programInfo->numFragmentProcessors(); i >= 1; --i) {
    fpStack.push_back(programInfo->getFragmentProcessor(i - 1));
  }
}

const FragmentProcessor* FragmentProcessor::Iter::next() {
  if (fpStack.empty()) {
    return nullptr;
  }
  const FragmentProcessor* back = fpStack.back();
  fpStack.pop_back();
  for (size_t i = 0; i < back->numChildProcessors(); ++i) {
    fpStack.push_back(back->childProcessor(back->numChildProcessors() - i - 1));
  }
  return back;
}

FragmentProcessor::CoordTransformIter::CoordTransformIter(const ProgramInfo* programInfo)
    : fpIter(programInfo) {
  currFP = fpIter.next();
}

const CoordTransform* FragmentProcessor::CoordTransformIter::next() {
  if (!currFP) {
    return nullptr;
  }
  while (currentIndex == currFP->numCoordTransforms()) {
    currentIndex = 0;
    currFP = fpIter.next();
    if (!currFP) {
      return nullptr;
    }
  }
  return currFP->coordTransform(currentIndex++);
}

void FragmentProcessor::setData(UniformData* vertexUniformData,
                                UniformData* fragmentUniformData) const {
  onSetData(vertexUniformData, fragmentUniformData);
}

Value<Float4> FragmentProcessor::emitChild(size_t childIndex, ShaderCtx& ctx,
                                           Value<Float4> inputColor) const {
  return emitChildAt(childIndex, ctx, {}, inputColor);
}

Value<Float4> FragmentProcessor::emitChildAt(size_t childIndex, ShaderCtx& ctx,
                                             Value<Float2> coordinate,
                                             Value<Float4> inputColor) const {
  if (!ctx.hasBuilder() || !ctx.hasProgram()) {
    return Value<Float4>();
  }
  // The child list is indexed, not searched: an index past it is a wiring fault the emission
  // reports instead of reading past the end.
  if (childIndex >= numChildProcessors()) {
    ctx.fail("child index " + std::to_string(childIndex) + " is out of range");
    return Value<Float4>();
  }
  const auto* child = childProcessor(childIndex);
  if (child == nullptr) {
    ctx.fail("child processor");
    return Value<Float4>();
  }
  auto scope = ctx.enterChild(child, childIndex, inputColor, coordinate);
  return child->emitCode(scope.ctx());
}

}  // namespace tgfx
