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

FragmentProcessorBuildState::FragmentProcessorBuildState(Context* context, size_t fixedSamplers)
    : FragmentProcessorBuildState(
          context, fixedSamplers,
          context && context->shaderCaps()
              ? static_cast<size_t>(std::max(0, context->shaderCaps()->maxFragmentSamplers))
              : 0) {
}

FragmentProcessorBuildState::FragmentProcessorBuildState(Context* context, size_t fixedSamplers,
                                                         size_t samplerLimit)
    : deviceLimit(context && context->shaderCaps()
                      ? static_cast<size_t>(std::max(0, context->shaderCaps()->maxFragmentSamplers))
                      : 0) {
  pushPass(fixedSamplers, samplerLimit);
}

FragmentProcessorBuildState::PassContext::PassContext(Context* context,
                                                      FragmentProcessorBuildState* parentState)
    : state(parentState) {
  if (state != nullptr) {
    passScope = PassScope(state);
  } else {
    localState.emplace(context);
    state = &localState.value();
  }
}

FragmentProcessorBuildState::PassScope::PassScope(FragmentProcessorBuildState* state,
                                                  size_t fixedSamplers)
    : state(state) {
  if (state != nullptr) {
    state->pushPass(fixedSamplers, state->deviceLimit);
  }
}

FragmentProcessorBuildState::PassScope::~PassScope() {
  release();
}

FragmentProcessorBuildState::PassScope::PassScope(PassScope&& other) noexcept : state(other.state) {
  other.state = nullptr;
}

FragmentProcessorBuildState::PassScope& FragmentProcessorBuildState::PassScope::operator=(
    PassScope&& other) noexcept {
  if (this != &other) {
    release();
    state = other.state;
    other.state = nullptr;
  }
  return *this;
}

void FragmentProcessorBuildState::PassScope::release() {
  if (state != nullptr) {
    state->popPass();
    state = nullptr;
  }
}

FragmentProcessorBuildState::TransientScope::TransientScope(FragmentProcessorBuildState* state)
    : state(state) {
  if (state != nullptr && !state->passes.empty()) {
    passIndex = state->passes.size() - 1;
    ++state->passes.back().transientDepth;
  }
}

FragmentProcessorBuildState::TransientScope::~TransientScope() {
  release();
}

FragmentProcessorBuildState::TransientScope::TransientScope(TransientScope&& other) noexcept
    : state(other.state), passIndex(other.passIndex) {
  other.state = nullptr;
}

FragmentProcessorBuildState::TransientScope& FragmentProcessorBuildState::TransientScope::operator=(
    TransientScope&& other) noexcept {
  if (this != &other) {
    release();
    state = other.state;
    passIndex = other.passIndex;
    other.state = nullptr;
  }
  return *this;
}

void FragmentProcessorBuildState::TransientScope::release() {
  if (state != nullptr && passIndex < state->passes.size()) {
    --state->passes[passIndex].transientDepth;
  }
  state = nullptr;
}

void FragmentProcessorBuildState::pushPass(size_t fixedSamplers, size_t limit) {
  PassState pass = {};
  pass.limit = limit;
  pass.usedSamplers = fixedSamplers;
  pass.exceeded = pass.limit > 0 && fixedSamplers > pass.limit;
  passes.push_back(std::move(pass));
}

void FragmentProcessorBuildState::popPass() {
  if (passes.empty()) {
    return;
  }
  bool childExceeded = passes.back().exceeded;
  passes.pop_back();
  if (!passes.empty() && childExceeded) {
    passes.back().exceeded = true;
  }
}

bool FragmentProcessorBuildState::canFit(size_t count) const {
  if (passes.empty()) {
    return false;
  }
  const auto& pass = passes.back();
  if (pass.limit == 0) {
    return true;
  }
  return pass.usedSamplers <= pass.limit && count <= pass.limit - pass.usedSamplers;
}

void FragmentProcessorBuildState::clearFailure() {
  if (!passes.empty()) {
    passes.back().exceeded = false;
  }
}

PlacementPtr<FragmentProcessor> FragmentProcessorBuildState::commitMaterialized(
    PlacementPtr<FragmentProcessor> leaf) {
  if (passes.empty()) {
    return nullptr;
  }
  auto& pass = passes.back();
  if (!leaf) {
    pass.exceeded = true;
    return nullptr;
  }
  auto count = leaf->estimatedTotalTextureSamplers();
  if (!canFit(count)) {
    pass.exceeded = true;
    return nullptr;
  }
  pass.usedSamplers += count;
  return leaf;
}

std::shared_ptr<Image> FragmentProcessorBuildState::findMaterialized(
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

void FragmentProcessorBuildState::addMaterialized(const std::shared_ptr<Image>& image,
                                                  const Rect& window, float drawScale,
                                                  uint32_t renderFlags,
                                                  std::shared_ptr<Image> materialized) {
  materializedEntries.push_back({image, window, drawScale, renderFlags, std::move(materialized)});
}

void FragmentProcessorBuildState::mergeCandidate(std::vector<ImageCost>& candidates,
                                                 const ImageCost& candidate) {
  for (auto& entry : candidates) {
    if (entry.image == candidate.image) {
      entry.samplers = std::max(entry.samplers, candidate.samplers);
      return;
    }
  }
  candidates.push_back(candidate);
}

void FragmentProcessorBuildState::addCandidate(const ImageCost& candidate) {
  if (passes.empty()) {
    return;
  }
  auto& pass = passes.back();
  if (pass.frames.empty() || pass.frames.back().boundaryDepth != pass.transientDepth) {
    return;
  }
  mergeCandidate(pass.frames.back().candidates, candidate);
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

void FragmentProcessorBuildState::recordImageCost(const ImageBuildInvocation& image, size_t count) {
  if (count > 1) {
    addCandidate({image, count});
  }
  if (passes.empty()) {
    return;
  }
  auto& imageCosts = passes.back().imageCosts;
  for (auto& entry : imageCosts) {
    if (entry.image == image) {
      entry.samplers = count;
      return;
    }
  }
  imageCosts.push_back({image, count});
}

size_t FragmentProcessorBuildState::imageCost(const ImageBuildInvocation& image) const {
  if (passes.empty()) {
    return 0;
  }
  for (const auto& entry : passes.back().imageCosts) {
    if (entry.image == image) {
      return entry.samplers;
    }
  }
  return 0;
}

bool FragmentProcessorBuildState::isForced(const ImageBuildInvocation& image) const {
  if (passes.empty()) {
    return false;
  }
  const auto& forcedImages = passes.back().forcedImages;
  return std::find(forcedImages.begin(), forcedImages.end(), image) != forcedImages.end();
}

bool FragmentProcessorBuildState::isRejected(const ImageBuildInvocation& image) const {
  if (passes.empty()) {
    return false;
  }
  const auto& rejectedImages = passes.back().rejectedImages;
  return std::find(rejectedImages.begin(), rejectedImages.end(), image) != rejectedImages.end();
}

void FragmentProcessorBuildState::rejectForced(const ImageBuildInvocation& image) {
  if (passes.empty()) {
    return;
  }
  auto& pass = passes.back();
  auto iter = std::find(pass.forcedImages.begin(), pass.forcedImages.end(), image);
  if (iter != pass.forcedImages.end()) {
    pass.forcedImages.erase(iter);
  }
  if (!isRejected(image)) {
    pass.rejectedImages.push_back(image);
  }
  pass.forcedFailure = true;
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

std::optional<Rect> ComputeMaterializedWindow(const Rect& supportWindow, const Rect& imageBounds,
                                              bool mipmapped, const SamplingArgs& samplingArgs,
                                              const FPArgs& args) {
  Rect window = {};
  if (mipmapped) {
    // Cropping a mipmapped image changes its mip generation grid, so keep the full image.
    window = imageBounds;
  } else {
    window = supportWindow;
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
  const auto imageBounds =
      Rect::MakeWH(static_cast<float>(image->width()), static_cast<float>(image->height()));
  auto supportWindow = ComputeSamplingSupportWindow(*image, args, samplingArgs, uvMatrix);
  if (!supportWindow) {
    return nullptr;
  }
  if (IsDecalOutside(*supportWindow, imageBounds, samplingArgs)) {
    return ConstColorProcessor::Make(args.context->drawingAllocator(), PMColor::Transparent(),
                                     InputMode::Ignore);
  }
  if (!state->canFit(1)) {
    return nullptr;
  }
  const bool mipmapped =
      image->hasMipmaps() && samplingArgs.sampling.mipmapMode != MipmapMode::None;
  auto window =
      ComputeMaterializedWindow(*supportWindow, imageBounds, mipmapped, samplingArgs, args);
  if (!window) {
    return nullptr;
  }
  auto materialized = state->findMaterialized(image, *window, args.drawScale, args.renderFlags);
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
      // materialization path bakes a texture instead of handing back the source subtree.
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
  SamplingArgs rebasedSamplingArgs = samplingArgs;
  if (samplingArgs.sampleArea.has_value()) {
    auto sampleArea = *samplingArgs.sampleArea;
    sampleArea.offset(-window->left, -window->top);
    const auto subsetBounds = Rect::MakeWH(window->width(), window->height());
    if (!sampleArea.intersect(subsetBounds)) {
      return nullptr;
    }
    rebasedSamplingArgs.sampleArea = sampleArea;
  }

  // The rasterized subset is addressed in subset-local coordinates.
  Matrix rebasedUVMatrix = Matrix::MakeTrans(-window->left, -window->top);
  if (uvMatrix != nullptr) {
    rebasedUVMatrix.preConcat(*uvMatrix);
  }
  // The rasterized image is the texture leaf of this pass. Locking its source creates an
  // independent offscreen pass and shares the owning draw's materialized windows.
  auto leafArgs = args;
  leafArgs.buildState = state;
  auto processor =
      materialized->asFragmentProcessor(leafArgs, rebasedSamplingArgs, &rebasedUVMatrix);
  if (processor == nullptr || state->failed()) {
    return nullptr;
  }
  if (!state->canFit(processor->estimatedTotalTextureSamplers())) {
    return nullptr;
  }
  if (!cached) {
    state->addMaterialized(image, *window, args.drawScale, args.renderFlags,
                           std::move(materialized));
  }
  return processor;
}

PlacementPtr<FragmentProcessor> FragmentProcessor::MakeImageInternal(
    std::shared_ptr<Image> image, const FPArgs& args, const SamplingArgs& samplingArgs,
    const Matrix* uvMatrix) {
  DEBUG_ASSERT(image != nullptr);
  auto state = args.buildState;
  DEBUG_ASSERT(state != nullptr);
  if (state->failed()) {
    return nullptr;
  }
  auto invocation = MakeImageInvocation(image, args, samplingArgs, uvMatrix);
  auto bake = [&]() {
    state->clearFailure();
    auto leaf = MakeMaterializedProcessor(image, args, samplingArgs, uvMatrix, state);
    return state->commitMaterialized(std::move(leaf));
  };
  const auto knownCost = state->imageCost(invocation);
  if (state->isForced(invocation)) {
    auto leaf = MakeMaterializedProcessor(image, args, samplingArgs, uvMatrix, state);
    if (!leaf) {
      state->rejectForced(invocation);
      return nullptr;
    }
    return state->commitMaterialized(std::move(leaf));
  }
  // A second read of the same source can reuse its measured cost before expanding the subtree.
  if (knownCost > 1 && !state->canFit(knownCost) && state->canFit(1)) {
    if (auto leaf = MakeMaterializedProcessor(image, args, samplingArgs, uvMatrix, state)) {
      return state->commitMaterialized(std::move(leaf));
    }
    if (state->failed()) {
      return nullptr;
    }
  }
  auto processor = state->buildProcessor(
      [&]() { return image->asFragmentProcessor(args, samplingArgs, uvMatrix); });
  if (processor) {
    state->recordImageCost(invocation, processor->estimatedTotalTextureSamplers());
    return processor;
  }
  if (state->failed() && knownCost != 1) {
    return bake();
  }
  return processor;
}

PlacementPtr<FragmentProcessor> FragmentProcessor::MakeImageWithBuildState(
    std::shared_ptr<Image> image, const FPArgs& args, const SamplingArgs& samplingArgs,
    const Matrix* uvMatrix, bool transient) {
  DEBUG_ASSERT(image != nullptr);
  auto state = args.buildState;
  auto ownsState = state == nullptr;
  std::optional<FragmentProcessorBuildState> localState;
  auto buildArgs = args;
  if (ownsState) {
    localState.emplace(args.context);
    state = &localState.value();
    buildArgs.buildState = state;
  }
  std::optional<FragmentProcessorBuildState::TransientScope> scope;
  if (transient) {
    scope.emplace(state);
  }
  auto processor = MakeImageInternal(std::move(image), buildArgs, samplingArgs, uvMatrix);
  if (state->failed()) {
    if (ownsState) {
      LOGE("FragmentProcessor::Make() Exceeded the fragment sampler budget.");
    }
    return nullptr;
  }
  return processor;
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
  return MakeImageWithBuildState(std::move(image), args, samplingArgs, uvMatrix, false);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::MakeTransientImage(
    std::shared_ptr<Image> image, const FPArgs& args, const SamplingArgs& samplingArgs,
    const Matrix* uvMatrix) {
  return MakeImageWithBuildState(std::move(image), args, samplingArgs, uvMatrix, true);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::MakeTransientImage(
    std::shared_ptr<Image> image, const FPArgs& args, const SamplingOptions& sampling,
    SrcRectConstraint constraint, const Matrix* uvMatrix) {
  SamplingArgs samplingArgs = SamplingArgs(TileMode::Clamp, TileMode::Clamp, sampling, constraint);
  return MakeTransientImage(std::move(image), args, samplingArgs, uvMatrix);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(
    std::shared_ptr<Shader> shader, const FPArgs& args, const Matrix* uvMatrix,
    const std::shared_ptr<ColorSpace>& dstColorSpace) {
  DEBUG_ASSERT(shader != nullptr);
  auto state = args.buildState;
  auto ownsState = state == nullptr;
  std::optional<FragmentProcessorBuildState> localState;
  auto buildArgs = args;
  if (ownsState) {
    localState.emplace(args.context);
    state = &localState.value();
    buildArgs.buildState = state;
  }
  auto processor = state->buildProcessor(
      [&]() { return shader->asFragmentProcessor(buildArgs, uvMatrix, dstColorSpace); });
  if (state->failed()) {
    if (ownsState) {
      LOGE("FragmentProcessor::Make() Exceeded the fragment sampler budget.");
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
  childSamplerCount += child->estimatedTotalTextureSamplers();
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
