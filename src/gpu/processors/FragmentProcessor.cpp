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
#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
#include <vector>
#include "ComposeFragmentProcessor.h"
#include "core/images/SubsetImage.h"
#include "core/utils/Log.h"
#include "gpu/ProgramInfo.h"
#include "gpu/ShaderCaps.h"
#include "gpu/processors/ConstColorProcessor.h"
#include "gpu/processors/FragmentProcessorBuildState.h"
#include "gpu/processors/XfermodeFragmentProcessor.h"
#include "tgfx/core/Image.h"
#include "tgfx/core/Shader.h"
#include "tgfx/gpu/Context.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {

bool FPArgs::hasSamplerBudgetFailure() const {
  return fpBuildState != nullptr && (fpBuildState->failed() || fpBuildState->overflowed());
}

FragmentProcessorBuildState::FragmentProcessorBuildState(Context* context, size_t fixedSamplers) {
  if (context != nullptr && context->shaderCaps() != nullptr) {
    auto maxSamplers = context->shaderCaps()->maxFragmentSamplers;
    if (maxSamplers > 0) {
      limit = static_cast<size_t>(maxSamplers);
    }
  }
  if (limit > 0 && fixedSamplers > limit) {
    failure = true;
  } else {
    liveSamplers = fixedSamplers;
  }
}

FragmentProcessorBuildState::FragmentProcessorBuildState(Context* /*context*/, size_t fixedSamplers,
                                                         size_t samplerLimit)
    : limit(samplerLimit) {
  if (limit > 0 && fixedSamplers > limit) {
    failure = true;
  } else {
    liveSamplers = fixedSamplers;
  }
}

bool FragmentProcessorBuildState::addFixedSamplers(size_t count) {
  if (failure) {
    return false;
  }
  if (limit > 0 && (liveSamplers > limit || count > limit - liveSamplers)) {
    failure = true;
    return false;
  }
  liveSamplers += count;
  return true;
}

bool FragmentProcessorBuildState::canCommitLeaf(size_t samplers) const {
  if (failure) {
    return false;
  }
  if (limit == 0) {
    return true;
  }
  return liveSamplers <= limit && samplers <= limit - liveSamplers;
}

bool FragmentProcessorBuildState::chargeStandalone(const FragmentProcessor* processor) {
  if (failure) {
    return false;
  }
  if (processor == nullptr) {
    return true;
  }
  DEBUG_ASSERT(frames.empty());
  return addFixedSamplers(processor->estimatedTotalTextureSamplers());
}

void FragmentProcessorBuildState::pushFrame() {
  frames.emplace_back();
  frames.back().materializationBoundaryDepth = materializationBoundaryDepth;
}

bool FragmentProcessorBuildState::finishFrame(size_t totalSamplers) {
  DEBUG_ASSERT(!frames.empty());
  auto frame = std::move(frames.back());
  frames.pop_back();
  DEBUG_ASSERT(liveSamplers >= frame.childSamplers);
  auto base = liveSamplers >= frame.childSamplers ? liveSamplers - frame.childSamplers : 0;
  if (limit > 0 && (base > limit || totalSamplers > limit - base)) {
    liveSamplers = base;
    return false;
  }
  liveSamplers = base + totalSamplers;
  if (!frames.empty()) {
    frames.back().childSamplers += totalSamplers;
    if (frame.materializationBoundaryDepth == frames.back().materializationBoundaryDepth) {
      for (const auto& image : frame.materializableImages) {
        auto& parentImages = frames.back().materializableImages;
        if (std::find(parentImages.begin(), parentImages.end(), image) == parentImages.end()) {
          parentImages.push_back(image);
        }
      }
    }
  }
  return true;
}

void FragmentProcessorBuildState::cancelFrame() {
  DEBUG_ASSERT(!frames.empty());
  auto frame = frames.back();
  frames.pop_back();
  DEBUG_ASSERT(liveSamplers >= frame.childSamplers);
  liveSamplers = liveSamplers >= frame.childSamplers ? liveSamplers - frame.childSamplers : 0;
}

bool FragmentProcessorBuildState::commitLeaf(size_t samplers) {
  if (!canCommitLeaf(samplers)) {
    return false;
  }
  liveSamplers += samplers;
  if (!frames.empty()) {
    frames.back().childSamplers += samplers;
  }
  return true;
}

std::shared_ptr<Image> FragmentProcessorMaterializationState::findMaterialized(
    const std::shared_ptr<Image>& image, const Rect& window, float drawScale,
    uint32_t renderFlags) const {
  for (const auto& entry : materializedEntries) {
    if (entry.image == image && entry.window == window && entry.drawScale == drawScale &&
        entry.renderFlags == renderFlags) {
      return entry.materialized;
    }
  }
  return nullptr;
}

void FragmentProcessorMaterializationState::addMaterialized(const std::shared_ptr<Image>& image,
                                                            const Rect& window, float drawScale,
                                                            uint32_t renderFlags,
                                                            std::shared_ptr<Image> materialized) {
  materializedEntries.push_back({image, window, drawScale, renderFlags, std::move(materialized)});
}

static bool SamplingArgsEqual(const SamplingArgs& first, const SamplingArgs& second) {
  return first.tileModeX == second.tileModeX && first.tileModeY == second.tileModeY &&
         first.sampling == second.sampling && first.constraint == second.constraint &&
         first.sampleArea == second.sampleArea;
}

bool ImageBuildInvocation::operator==(const ImageBuildInvocation& other) const {
  return image == other.image && drawRect == other.drawRect && uvMatrix == other.uvMatrix &&
         SamplingArgsEqual(samplingArgs, other.samplingArgs) && drawScale == other.drawScale;
}

void FragmentProcessorBuildState::recordImageSamplerCost(const ImageBuildInvocation& image,
                                                         size_t samplers) {
  for (auto& entry : imageSamplerCosts) {
    if (entry.image == image) {
      entry.samplers = std::max(entry.samplers, samplers);
      return;
    }
  }
  imageSamplerCosts.push_back({image, samplers});
}

size_t FragmentProcessorBuildState::imageSamplerCost(const ImageBuildInvocation& image) const {
  for (const auto& entry : imageSamplerCosts) {
    if (entry.image == image) {
      return entry.samplers;
    }
  }
  return 0;
}

void FragmentProcessorBuildState::recordMaterializableImage(const ImageBuildInvocation& image) {
  if (image.image == nullptr || frames.empty() ||
      frames.back().materializationBoundaryDepth < materializationBoundaryDepth) {
    return;
  }
  auto& images = frames.back().materializableImages;
  if (std::find(images.begin(), images.end(), image) == images.end()) {
    images.push_back(image);
  }
}

std::vector<ImageBuildInvocation> FragmentProcessorBuildState::currentFrameMaterializableImages()
    const {
  if (frames.empty()) {
    return {};
  }
  return frames.back().materializableImages;
}

size_t FragmentProcessor::totalTextureSamplers() const {
  size_t total = 0;
  for (FragmentProcessor::Iter iter(this); auto* child = iter.next();) {
    total += child->numTextureSamplers();
  }
  return total;
}

size_t FragmentProcessor::estimatedTotalTextureSamplers() const {
  if (cachedEstimatedTotalTextureSamplers != kInvalidSamplerCount) {
    return cachedEstimatedTotalTextureSamplers;
  }
  auto total = estimatedTextureSamplers();
  auto allChildrenCached = true;
  for (size_t i = 0; i < numChildProcessors(); ++i) {
    auto child = childProcessor(i);
    if (child->cachedEstimatedTotalTextureSamplers == kInvalidSamplerCount) {
      allChildrenCached = false;
      break;
    }
    total += child->cachedEstimatedTotalTextureSamplers;
  }
  if (allChildrenCached) {
    cachedEstimatedTotalTextureSamplers = total;
    return total;
  }
  struct StackEntry {
    const FragmentProcessor* processor = nullptr;
    size_t nextChild = 0;
    size_t total = 0;
  };
  std::vector<StackEntry> stack;
  stack.push_back({this, 0, estimatedTextureSamplers()});
  while (!stack.empty()) {
    auto& entry = stack.back();
    if (entry.nextChild < entry.processor->numChildProcessors()) {
      auto child = entry.processor->childProcessor(entry.nextChild++);
      if (child->cachedEstimatedTotalTextureSamplers != kInvalidSamplerCount) {
        entry.total += child->cachedEstimatedTotalTextureSamplers;
      } else {
        stack.push_back({child, 0, child->estimatedTextureSamplers()});
      }
    } else {
      auto completedTotal = entry.total;
      entry.processor->cachedEstimatedTotalTextureSamplers = completedTotal;
      stack.pop_back();
      if (!stack.empty()) {
        stack.back().total += completedTotal;
      }
    }
  }
  return cachedEstimatedTotalTextureSamplers;
}

namespace {

bool IsPeriodicTileMode(TileMode tileMode) {
  return tileMode == TileMode::Repeat || tileMode == TileMode::Mirror;
}

void ClampWindowAxis(float* begin, float* end, float imageBegin, float imageEnd,
                     TileMode tileMode) {
  if (IsPeriodicTileMode(tileMode)) {
    *begin = imageBegin;
    *end = imageEnd;
    return;
  }
  if (tileMode == TileMode::Clamp) {
    if (*end <= imageBegin) {
      *begin = imageBegin;
      *end = std::min(imageBegin + 1.0f, imageEnd);
      return;
    }
    if (*begin >= imageEnd) {
      *end = imageEnd;
      *begin = std::max(imageEnd - 1.0f, imageBegin);
      return;
    }
  }
  *begin = std::max(*begin, imageBegin);
  *end = std::min(*end, imageEnd);
}

std::optional<Rect> ComputeSamplingSupportWindow(const Image& image, const FPArgs& args,
                                                 const SamplingArgs& samplingArgs,
                                                 const Matrix* uvMatrix) {
  if (args.context == nullptr || args.drawRect.isEmpty()) {
    return std::nullopt;
  }
  Rect window = args.drawRect;
  if (uvMatrix != nullptr) {
    window = uvMatrix->mapRect(window);
  }
  if (window.isEmpty()) {
    return std::nullopt;
  }
  const bool linear = samplingArgs.sampling.minFilterMode == FilterMode::Linear ||
                      samplingArgs.sampling.magFilterMode == FilterMode::Linear;
  const bool mipmapped = image.hasMipmaps() && samplingArgs.sampling.mipmapMode != MipmapMode::None;
  if (linear || mipmapped) {
    // Bilinear taps may read one source texel beyond the mapped draw bounds.
    window.outset(1.0f, 1.0f);
  }
  return window;
}

bool IsDecalOutside(const Rect& window, const Rect& imageBounds, const SamplingArgs& samplingArgs) {
  return (samplingArgs.tileModeX == TileMode::Decal &&
          (window.right <= imageBounds.left || window.left >= imageBounds.right)) ||
         (samplingArgs.tileModeY == TileMode::Decal &&
          (window.bottom <= imageBounds.top || window.top >= imageBounds.bottom));
}

bool ExceedsMaxTextureDimension(const FPArgs& args, const Rect& window) {
  if (args.context->gpu() == nullptr) {
    return false;
  }
  const auto maxDimension = args.context->gpu()->limits()->maxTextureDimension2D;
  return maxDimension > 0 && (window.width() > static_cast<float>(maxDimension) ||
                              window.height() > static_cast<float>(maxDimension));
}

std::optional<Rect> ComputeMaterializedWindow(const Image& image, const FPArgs& args,
                                              const SamplingArgs& samplingArgs,
                                              const Matrix* uvMatrix) {
  auto supportWindow = ComputeSamplingSupportWindow(image, args, samplingArgs, uvMatrix);
  if (!supportWindow) {
    return std::nullopt;
  }
  auto imageBounds =
      Rect::MakeWH(static_cast<float>(image.width()), static_cast<float>(image.height()));
  if (IsDecalOutside(*supportWindow, imageBounds, samplingArgs)) {
    return std::nullopt;
  }
  const bool mipmapped = image.hasMipmaps() && samplingArgs.sampling.mipmapMode != MipmapMode::None;
  Rect window = {};
  if (mipmapped) {
    // Cropping a mipmapped image changes its mip generation grid, so keep the full image.
    window = imageBounds;
  } else {
    window = *supportWindow;
    ClampWindowAxis(&window.left, &window.right, imageBounds.left, imageBounds.right,
                    samplingArgs.tileModeX);
    ClampWindowAxis(&window.top, &window.bottom, imageBounds.top, imageBounds.bottom,
                    samplingArgs.tileModeY);
    window.roundOut();
    if (!window.intersect(imageBounds) || window.isEmpty()) {
      return std::nullopt;
    }
  }
  if (ExceedsMaxTextureDimension(args, window)) {
    return std::nullopt;
  }
  return window;
}

PlacementPtr<FragmentProcessor> MakeWindowProcessor(const std::shared_ptr<Image>& materializedImage,
                                                    const FPArgs& args,
                                                    const SamplingArgs& samplingArgs,
                                                    const Matrix* uvMatrix, const Rect& window) {
  SamplingArgs rebasedSamplingArgs = samplingArgs;
  if (samplingArgs.sampleArea.has_value()) {
    auto sampleArea = *samplingArgs.sampleArea;
    sampleArea.offset(-window.left, -window.top);
    const auto subsetBounds = Rect::MakeWH(window.width(), window.height());
    if (!sampleArea.intersect(subsetBounds)) {
      return nullptr;
    }
    rebasedSamplingArgs.sampleArea = sampleArea;
  }

  // The rasterized subset is addressed in subset-local coordinates.
  Matrix rebasedUVMatrix = Matrix::MakeTrans(-window.left, -window.top);
  if (uvMatrix != nullptr) {
    rebasedUVMatrix.preConcat(*uvMatrix);
  }
  auto leafArgs = args;
  // The materialized leaf reads a baked texture, so it must not inherit the outer composition
  // budget. The materialization state is kept: the offscreen pass that bakes this leaf belongs to
  // the same draw and must reuse what that draw already baked.
  leafArgs.fpBuildState = nullptr;
  return FragmentProcessor::Make(materializedImage, leafArgs, rebasedSamplingArgs,
                                 &rebasedUVMatrix);
}

ImageBuildInvocation MakeImageInvocation(const std::shared_ptr<Image>& image, const FPArgs& args,
                                         const SamplingArgs& samplingArgs, const Matrix* uvMatrix) {
  ImageBuildInvocation invocation = {};
  invocation.image = image;
  invocation.drawRect = args.drawRect;
  if (uvMatrix != nullptr) {
    invocation.uvMatrix = *uvMatrix;
  }
  invocation.samplingArgs = samplingArgs;
  invocation.drawScale = args.drawScale;
  return invocation;
}

}  // namespace

PlacementPtr<FragmentProcessor> FragmentProcessor::MakeMaterializedProcessor(
    const std::shared_ptr<Image>& image, const FPArgs& args, const SamplingArgs& samplingArgs,
    const Matrix* uvMatrix, FragmentProcessorBuildState* state) {
  const auto invocation = MakeImageInvocation(image, args, samplingArgs, uvMatrix);
  const auto imageBounds =
      Rect::MakeWH(static_cast<float>(image->width()), static_cast<float>(image->height()));
  auto supportWindow = ComputeSamplingSupportWindow(*image, args, samplingArgs, uvMatrix);
  if (supportWindow && IsDecalOutside(*supportWindow, imageBounds, samplingArgs)) {
    auto transparent = ConstColorProcessor::Make(args.context->drawingAllocator(),
                                                 PMColor::Transparent(), InputMode::Ignore);
    if (transparent == nullptr || !state->commitLeaf(0)) {
      return nullptr;
    }
    state->clearOverflow();
    state->clearMaterializationCandidate();
    return transparent;
  }
  if (state->imageSamplerCost(invocation) == 1) {
    return nullptr;
  }
  auto window = ComputeMaterializedWindow(*image, args, samplingArgs, uvMatrix);
  if (!window) {
    return nullptr;
  }
  // FragmentProcessor::Make() always seeds a materialization state, so this is never null.
  auto materializationState = args.materializationState;
  DEBUG_ASSERT(materializationState != nullptr);
  auto materialized =
      materializationState->findMaterialized(image, *window, args.drawScale, args.renderFlags);
  auto cached = materialized != nullptr;
  if (!cached) {
    auto subset = image->makeSubset(*window);
    if (subset == nullptr) {
      return nullptr;
    }
    materialized = subset->makeRasterized();
    if (materialized == image) {
      // Image::makeSubset() returns the original image for full bounds, and an already-rasterized
      // image returns itself from makeRasterized(). Wrap the full window in a fresh subset so the
      // materialization path bakes a texture instead of handing back the source subtree. The baked
      // leaf costs one sampler per texture plane, so a planar YUV source still needs more than one.
      subset = SubsetImage::MakeFrom(image, *window);
      if (subset == nullptr) {
        return nullptr;
      }
      materialized = subset->makeRasterized();
    }
    if (materialized == nullptr || materialized == image) {
      return nullptr;
    }
  }
  auto processor = MakeWindowProcessor(materialized, args, samplingArgs, uvMatrix, *window);
  if (processor == nullptr) {
    return nullptr;
  }
  if (!state->commitLeaf(processor->estimatedTotalTextureSamplers())) {
    return nullptr;
  }
  if (!cached) {
    materializationState->addMaterialized(image, *window, args.drawScale, args.renderFlags,
                                          std::move(materialized));
  }
  state->clearOverflow();
  state->clearMaterializationCandidate();
  return processor;
}

PlacementPtr<FragmentProcessor> FragmentProcessor::MakeImageInternal(
    std::shared_ptr<Image> image, const FPArgs& args, const SamplingArgs& inputSamplingArgs,
    const Matrix* uvMatrix) {
  DEBUG_ASSERT(image != nullptr);
  auto state = args.fpBuildState;
  DEBUG_ASSERT(state != nullptr);
  if (state->failed() || state->overflowed()) {
    return nullptr;
  }
  const auto& samplingArgs = inputSamplingArgs;
  const auto invocation = MakeImageInvocation(image, args, samplingArgs, uvMatrix);
  if (state->shouldForceMaterialize(invocation)) {
    auto materialized = MakeMaterializedProcessor(image, args, samplingArgs, uvMatrix, state);
    if (materialized != nullptr) {
      return materialized;
    }
    state->markOverflow();
    return nullptr;
  }

  while (true) {
    if (state->hasSamplerLimit() && state->usedSamplers() >= state->samplerLimit()) {
      if (state->imageSamplerCost(invocation) != 1) {
        state->recordMaterializationCandidate(invocation);
      }
      state->markOverflow();
      return nullptr;
    }
    state->clearMaterializationCandidate();
    state->pushFrame();
    auto processor = image->asFragmentProcessor(args, samplingArgs, uvMatrix);
    if (state->failed()) {
      state->cancelFrame();
      return nullptr;
    }
    if (state->overflowed()) {
      state->cancelFrame();
      state->clearOverflow();
      if (auto candidate = state->takeMaterializationCandidate(&invocation)) {
        state->forceMaterialize(*candidate);
        continue;
      }
      if (auto materialized =
              MakeMaterializedProcessor(image, args, samplingArgs, uvMatrix, state)) {
        return materialized;
      }
      state->markOverflow();
      return nullptr;
    }
    if (processor == nullptr) {
      state->cancelFrame();
      return nullptr;
    }
    auto totalSamplers = processor->estimatedTotalTextureSamplers();
    if (state->finishFrame(totalSamplers)) {
      state->recordImageSamplerCost(invocation, totalSamplers);
      if (totalSamplers > 1) {
        state->recordMaterializableImage(invocation);
      }
      return processor;
    }
    if (totalSamplers <= 1) {
      state->markOverflow();
      return nullptr;
    }
    if (auto materialized = MakeMaterializedProcessor(image, args, samplingArgs, uvMatrix, state)) {
      return materialized;
    }
    state->markOverflow();
    return nullptr;
  }
}

static std::optional<ImageBuildInvocation> ChooseShaderMaterializationCandidate(
    FragmentProcessorBuildState* state, const std::vector<ImageBuildInvocation>& images) {
  std::optional<ImageBuildInvocation> result = std::nullopt;
  size_t bestCost = 0;
  for (const auto& image : images) {
    if (image.image == nullptr || state->shouldForceMaterialize(image)) {
      continue;
    }
    auto cost = state->imageSamplerCost(image);
    if (cost > 1 && cost > bestCost) {
      result = image;
      bestCost = cost;
    }
  }
  if (result.has_value()) {
    return result;
  }
  auto pending = state->takeMaterializationCandidate(nullptr);
  if (pending.has_value() && state->imageSamplerCost(*pending) != 1) {
    return pending;
  }
  return std::nullopt;
}

PlacementPtr<FragmentProcessor> FragmentProcessor::MakeShaderInternal(
    std::shared_ptr<Shader> shader, const FPArgs& args, const Matrix* uvMatrix,
    const std::shared_ptr<ColorSpace>& dstColorSpace) {
  DEBUG_ASSERT(shader != nullptr);
  auto state = args.fpBuildState;
  DEBUG_ASSERT(state != nullptr);
  while (true) {
    if (state->failed() || state->overflowed()) {
      return nullptr;
    }
    state->clearOverflow();
    state->clearMaterializationCandidate();
    state->pushFrame();
    auto processor = shader->asFragmentProcessor(args, uvMatrix, dstColorSpace);
    if (state->failed()) {
      state->cancelFrame();
      return nullptr;
    }
    std::vector<ImageBuildInvocation> candidates;
    if (state->overflowed()) {
      candidates = state->currentFrameMaterializableImages();
      state->cancelFrame();
    } else if (processor == nullptr) {
      state->cancelFrame();
      return nullptr;
    } else {
      auto totalSamplers = processor->estimatedTotalTextureSamplers();
      candidates = state->currentFrameMaterializableImages();
      if (state->finishFrame(totalSamplers)) {
        return processor;
      }
    }
    auto candidate = ChooseShaderMaterializationCandidate(state, candidates);
    if (!candidate.has_value()) {
      state->markOverflow();
      if (!state->hasActiveFrame()) {
        state->markFailed();
        state->clearOverflow();
      }
      return nullptr;
    }
    state->forceMaterialize(*candidate);
    state->clearMaterializationCandidate();
    state->clearOverflow();
  }
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(std::shared_ptr<Image> image,
                                                        const FPArgs& args,
                                                        const SamplingOptions& sampling,
                                                        SrcRectConstraint constraint,
                                                        const Matrix* uvMatrix) {
  DEBUG_ASSERT(image != nullptr);
  SamplingArgs samplingArgs = SamplingArgs(TileMode::Clamp, TileMode::Clamp, sampling, constraint);
  return Make(std::move(image), args, samplingArgs, uvMatrix);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(
    std::shared_ptr<Image> image, const FPArgs& args, TileMode tileModeX, TileMode tileModeY,
    const SamplingOptions& sampling, SrcRectConstraint constraint, const Matrix* uvMatrix) {
  DEBUG_ASSERT(image != nullptr);
  SamplingArgs samplingArgs = SamplingArgs(tileModeX, tileModeY, sampling, constraint);
  return Make(std::move(image), args, samplingArgs, uvMatrix);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(std::shared_ptr<Image> image,
                                                        const FPArgs& args,
                                                        const SamplingArgs& samplingArgs,
                                                        const Matrix* uvMatrix) {
  DEBUG_ASSERT(image != nullptr);
  auto state = args.fpBuildState;
  auto ownsState = state == nullptr;
  FragmentProcessorBuildState localState(args.context);
  FragmentProcessorMaterializationState localMaterializationState;
  auto buildArgs = args;
  if (ownsState) {
    state = &localState;
    buildArgs.fpBuildState = state;
  }
  if (buildArgs.materializationState == nullptr) {
    buildArgs.materializationState = &localMaterializationState;
  }
  auto processor = MakeImageInternal(std::move(image), buildArgs, samplingArgs, uvMatrix);
  if (state->failed() || state->overflowed()) {
    if (ownsState) {
      LOGE("FragmentProcessor::Make() Exceeded the fragment sampler budget.");
      state->markFailed();
      state->clearOverflow();
    }
    return nullptr;
  }
  return processor;
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(
    std::shared_ptr<Shader> shader, const FPArgs& args, const Matrix* uvMatrix,
    const std::shared_ptr<ColorSpace>& dstColorSpace) {
  DEBUG_ASSERT(shader != nullptr);
  auto state = args.fpBuildState;
  auto ownsState = state == nullptr;
  FragmentProcessorBuildState localState(args.context);
  FragmentProcessorMaterializationState localMaterializationState;
  auto buildArgs = args;
  if (ownsState) {
    state = &localState;
    buildArgs.fpBuildState = state;
  }
  if (buildArgs.materializationState == nullptr) {
    buildArgs.materializationState = &localMaterializationState;
  }
  auto processor = MakeShaderInternal(std::move(shader), buildArgs, uvMatrix, dstColorSpace);
  if (state->failed() || state->overflowed()) {
    if (ownsState) {
      LOGE("FragmentProcessor::Make() Exceeded the fragment sampler budget.");
      state->markFailed();
      state->clearOverflow();
    }
    return nullptr;
  }
  return processor;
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

void FragmentProcessor::computeProcessorKey(Context* context, BytesKey* bytesKey) const {
  bytesKey->write(classID());
  onComputeProcessorKey(bytesKey);
  auto textureSamplerCount = onCountTextureSamplers();
  for (size_t i = 0; i < textureSamplerCount; ++i) {
    auto texture = textureAt(i);
    if (texture != nullptr) {
      TextureView::ComputeTextureKey(texture, bytesKey);
    }
  }
  for (const auto& childProcessor : childProcessors) {
    childProcessor->computeProcessorKey(context, bytesKey);
  }
}

size_t FragmentProcessor::registerChildProcessor(PlacementPtr<FragmentProcessor> child) {
  auto index = childProcessors.size();
  childProcessors.push_back(std::move(child));
  return index;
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

void FragmentProcessor::emitChild(size_t childIndex, const std::string& inputColor,
                                  std::string* outputColor, EmitArgs& args,
                                  std::function<std::string(std::string_view)> coordFunc) const {
  auto fragBuilder = args.fragBuilder;
  auto programInfo = fragBuilder->getProgramInfo();
  outputColor->append(programInfo->getMangledSuffix(this));
  fragBuilder->codeAppendf("vec4 %s;", outputColor->c_str());
  internalEmitChild(childIndex, inputColor, *outputColor, args, std::move(coordFunc));
}

void FragmentProcessor::emitChild(size_t childIndex, const std::string& inputColor,
                                  EmitArgs& parentArgs) const {
  internalEmitChild(childIndex, inputColor, parentArgs.outputColor, parentArgs);
}

void FragmentProcessor::internalEmitChild(
    size_t childIndex, const std::string& inputColor, const std::string& outputColor,
    EmitArgs& args, std::function<std::string(std::string_view)> coordFunc) const {
  auto fragBuilder = args.fragBuilder;
  const auto childProc = childProcessor(childIndex);
  fragBuilder->onBeforeChildProcEmitCode(childProc);  // call first so mangleString is updated
  auto programInfo = fragBuilder->getProgramInfo();
  // Prepare a mangled input color variable if the default is not used,
  // inputName remains the empty string if no variable is needed.
  std::string inputName;
  if (!inputColor.empty() && inputColor != "vec4(1.0)") {
    // The input name is based off of the current mangle string, and
    // since this is called after onBeforeChildProcEmitCode(), it will be
    // unique to the child processor (exactly what we want for its input).
    inputName += "_childInput";
    inputName += programInfo->getMangledSuffix(childProc);
    fragBuilder->codeAppendf("vec4 %s = %s;", inputName.c_str(), inputColor.c_str());
  }

  // emit the code for the child in its own scope
  fragBuilder->codeAppend("{\n");
  fragBuilder->codeAppendf("// Processor%d : %s\n", programInfo->getProcessorIndex(childProc),
                           childProc->name().c_str());
  TransformedCoordVars coordVars = args.transformedCoords->childInputs(childIndex);
  TextureSamplers textureSamplers = args.textureSamplers->childInputs(childIndex);

  EmitArgs childArgs(fragBuilder, args.uniformHandler, outputColor,
                     inputName.empty() ? "vec4(1.0)" : inputName, args.inputSubset, &coordVars,
                     &textureSamplers, std::move(coordFunc));
  childProcessor(childIndex)->emitCode(childArgs);
  fragBuilder->codeAppend("}\n");

  fragBuilder->onAfterChildProcEmitCode();
}

template <typename T, size_t (FragmentProcessor::*COUNT)() const>
FragmentProcessor::BuilderInputProvider<T, COUNT>
FragmentProcessor::BuilderInputProvider<T, COUNT>::childInputs(size_t childIndex) const {
  const FragmentProcessor* child = fragmentProcessor->childProcessor(childIndex);
  FragmentProcessor::Iter iter(fragmentProcessor);
  int numToSkip = 0;
  while (true) {
    const FragmentProcessor* processor = iter.next();
    if (processor == child) {
      return BuilderInputProvider(child, t + numToSkip);
    }
    numToSkip += (processor->*COUNT)();
  }
}

}  // namespace tgfx
