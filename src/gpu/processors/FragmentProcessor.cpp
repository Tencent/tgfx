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
  const bool mipmapped =
      image.hasMipmaps() && samplingArgs.sampling.mipmapMode != MipmapMode::None;
  return !mipmapped;
}

bool ComputeBudgetWindow(const ImageSamplingInfo& info, int maxDimension, Rect* window) {
  if (maxDimension <= 0 || info.imageSize.width <= 0 || info.imageSize.height <= 0) {
    return false;
  }
  auto w = info.drawRect;
  if (info.uvMatrix.has_value()) {
    w = info.uvMatrix->mapRect(w);
  }
  if (w.isEmpty()) {
    return false;
  }
  if (info.sampling.minFilterMode == FilterMode::Linear ||
      info.sampling.magFilterMode == FilterMode::Linear) {
    // Keep a one-texel halo so bilinear reads near the draw edge do not clamp to the baked border.
    w.outset(1.0f, 1.0f);
  }
  const auto imageBounds = Rect::MakeWH(static_cast<float>(info.imageSize.width),
                                        static_cast<float>(info.imageSize.height));
  if (!w.intersect(imageBounds)) {
    return false;
  }
  w.roundOut();
  if (w.width() < 1.0f || w.height() < 1.0f || w.width() > static_cast<float>(maxDimension) ||
      w.height() > static_cast<float>(maxDimension)) {
    return false;
  }
  *window = w;
  return true;
}

void SearchBudgetCandidate(const FragmentProcessor* current, size_t offscreenBudget,
                           int maxDimension, std::vector<size_t>* currentPath,
                           FragmentProcessor::BudgetCandidate* best, bool* found) {
  if (current == nullptr) {
    return;
  }
  const auto childCount = current->numChildProcessors();
  for (size_t i = 0; i < childCount; ++i) {
    currentPath->push_back(i);
    SearchBudgetCandidate(current->childProcessor(i), offscreenBudget, maxDimension, currentPath,
                          best, found);
    currentPath->pop_back();
  }
  const auto cost = current->estimatedTotalTextureSamplers();
  if (cost <= 1 || cost > offscreenBudget || (*found && cost < best->cost)) {
    return;
  }
  const auto* info = current->getImageSamplingInfo();
  if (info == nullptr || !info->canRasterize) {
    return;
  }
  Rect window = {};
  if (!ComputeBudgetWindow(*info, maxDimension, &window)) {
    return;
  }
  best->cost = cost;
  best->window = window;
  best->path = *currentPath;
  *found = true;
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

size_t FragmentProcessor::recomputeChildSamplers() {
  childSamplerCount = 0;
  for (auto& child : childProcessors) {
    if (child) {
      childSamplerCount += child->recomputeChildSamplers();
    }
  }
  return estimatedTotalTextureSamplers();
}

bool FragmentProcessor::findBudgetCandidate(size_t offscreenBudget, int maxDimension,
                                            BudgetCandidate* candidate) const {
  if (candidate == nullptr || maxDimension <= 0) {
    return false;
  }
  BudgetCandidate best;
  bool found = false;
  std::vector<size_t> currentPath;
  SearchBudgetCandidate(this, offscreenBudget, maxDimension, &currentPath, &best, &found);
  if (found) {
    *candidate = std::move(best);
  }
  return found;
}

PlacementPtr<FragmentProcessor> FragmentProcessor::takeChildAtPath(
    const std::vector<size_t>& path) {
  DEBUG_ASSERT(!path.empty());
  FragmentProcessor* parent = this;
  for (size_t i = 0; i + 1 < path.size(); ++i) {
    parent = parent->childProcessors[path[i]].get();
    DEBUG_ASSERT(parent != nullptr);
  }
  return std::move(parent->childProcessors[path.back()]);
}

void FragmentProcessor::placeChildAtPath(const std::vector<size_t>& path,
                                         PlacementPtr<FragmentProcessor> child) {
  DEBUG_ASSERT(!path.empty());
  FragmentProcessor* parent = this;
  for (size_t i = 0; i + 1 < path.size(); ++i) {
    parent = parent->childProcessors[path[i]].get();
    DEBUG_ASSERT(parent != nullptr);
  }
  parent->childProcessors[path.back()] = std::move(child);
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
