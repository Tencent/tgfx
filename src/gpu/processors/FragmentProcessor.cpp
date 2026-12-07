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
PlacementPtr<FragmentProcessor> FragmentProcessor::Make(std::shared_ptr<Image> image,
                                                        const FPArgs& args,
                                                        const SamplingOptions& sampling,
                                                        SrcRectConstraint constraint,
                                                        const Matrix* uvMatrix) {
  DEBUG_ASSERT(image != nullptr);
  SamplingArgs samplingArgs = SamplingArgs(TileMode::Clamp, TileMode::Clamp, sampling, constraint);
  return image->asFragmentProcessor(args, samplingArgs, uvMatrix);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(
    std::shared_ptr<Image> image, const FPArgs& args, TileMode tileModeX, TileMode tileModeY,
    const SamplingOptions& sampling, SrcRectConstraint constraint, const Matrix* uvMatrix) {
  DEBUG_ASSERT(image != nullptr);
  SamplingArgs samplingArgs = SamplingArgs(tileModeX, tileModeY, sampling, constraint);
  return image->asFragmentProcessor(args, samplingArgs, uvMatrix);
}

PlacementPtr<FragmentProcessor> FragmentProcessor::Make(std::shared_ptr<Image> image,
                                                        const FPArgs& args,
                                                        const SamplingArgs& samplingArgs,
                                                        const Matrix* uvMatrix) {
  DEBUG_ASSERT(image != nullptr);
  return image->asFragmentProcessor(args, samplingArgs, uvMatrix);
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
  // Three facts below shape the emitted code but no subclass field names them, so each count is
  // written before the entries it frames: two trees listing the same processors in the same
  // pre-order differ in their coordinate transforms, their samplers or their child boundaries
  // without changing any node's own key.
  bytesKey->write(static_cast<uint32_t>(coordTransforms.size()));
  for (const auto& coordTransform : coordTransforms) {
    bytesKey->write(static_cast<uint32_t>(coordTransform->matrix.hasPerspective() ? 1 : 0));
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

void FragmentProcessor::internalEmitChild(size_t childIndex, const std::string& outputColor,
                                          EmitArgs& args, ValueID inputColorValue,
                                          ValueID coordinateOverride,
                                          ValueID* childOutputValue) const {
  auto fragBuilder = args.fragBuilder;
  const auto childProc = childProcessor(childIndex);
  fragBuilder->onBeforeChildProcEmitCode(childProc);  // call first so mangleString is updated
  auto programInfo = fragBuilder->getProgramInfo();

  TransformedCoordVars coordVars = args.transformedCoords->childInputs(childIndex);
  TextureSamplers textureSamplers = args.textureSamplers->childInputs(childIndex);

  // A non-default input becomes a local minted after onBeforeChildProcEmitCode(), so its mangled
  // name is unique to the child. The local must carry the parent-side value: without the
  // assignment the IR printer sees an unresolved name (the text route's aliasValue did this job
  // before).
  ValueID childInputValue = args.inputValue;
  if (inputColorValue != INVALID_VALUE_ID) {
    std::string inputName = "_childInput";
    inputName += programInfo->getMangledSuffix(childProc);
    childInputValue = args.irBuilder->CreateValue(SLType::Float4, Precision::High,
                                                  IRValueKind::Local, inputName);
    args.irBuilder->Assign({childInputValue, ""}, inputColorValue);
  }
  // The interned lookup dedupes by name: when the parent already registered this name (the
  // chain's output value), the child's store lands on that exact value instead of minting a
  // same-named twin the registry never sees.
  const auto irChildOutputValue = args.irBuilder->CreateValue(
      SLType::Float4, Precision::High, IRValueKind::Local, outputColor);
  EmitArgs childArgs(fragBuilder, args.programBuilder, outputColor, args.inputSubsetValue,
                     &coordVars, &textureSamplers, args.irBuilder, childInputValue,
                     irChildOutputValue, args.samplerValues);
  childArgs.setCoordinateOverride(coordinateOverride);
  childProcessor(childIndex)->emitCode(childArgs);

  fragBuilder->onAfterChildProcEmitCode();
  if (childOutputValue != nullptr) {
    *childOutputValue = irChildOutputValue;
  }
}

ValueID FragmentProcessor::emitChildIR(size_t childIndex, std::string outputColor, EmitArgs& args,
                                       ValueID inputColorValue, ValueID coordinateOverride) const {
  auto fragBuilder = args.fragBuilder;
  auto programInfo = fragBuilder->getProgramInfo();
  outputColor.append(programInfo->getMangledSuffix(this));
  ValueID childOutput = INVALID_VALUE_ID;
  // Only the statements this child appended can define its output; scanning the whole program
  // would also match a statement some unrelated processor wrote.
  const auto statementsBefore = args.irBuilder->IR().statements.size();
  internalEmitChild(childIndex, outputColor, args, inputColorValue, coordinateOverride,
                    &childOutput);
  // The IR contract: a child that returns an output value must define it, or the printed body
  // references a value nothing writes and the stage silently draws nothing.
  if (childOutput != INVALID_VALUE_ID) {
    const auto& ir = args.irBuilder->IR();
    bool defined = false;
    for (size_t index = statementsBefore; index < ir.statements.size(); ++index) {
      const auto& statement = ir.statements[index];
      if ((statement.kind == IRStatementKind::Assign ||
           statement.kind == IRStatementKind::StoreOutput) &&
          statement.dst.base == childOutput) {
        defined = true;
        break;
      }
    }
    if (!defined) {
      const auto* child = childProcessor(childIndex);
      const std::string outputName =
          childOutput < ir.values.size() ? ir.values[childOutput].debugName : std::string();
      const std::string childName = child != nullptr ? child->name() : "?";
      LOGE("IRContract: child %zu '%s' never defines its output '%s' (id=%u)", childIndex,
           childName.c_str(), outputName.c_str(), childOutput);
    }
  }
  return childOutput;
}

Value<Float4> FragmentProcessor::emitChild(size_t childIndex, std::string debugName,
                                           EmitArgs& parentArgs, Value<Float4> inputColor) const {
  if (parentArgs.irBuilder == nullptr) {
    return Value<Float4>();
  }
  return Value<Float4>::Make(
      parentArgs.irBuilder, emitChildIR(childIndex, std::move(debugName), parentArgs, inputColor.id()));
}

Value<Float4> FragmentProcessor::emitChildAt(size_t childIndex, std::string debugName,
                                             EmitArgs& parentArgs, Value<Float2> coordinate,
                                             Value<Float4> inputColor) const {
  if (parentArgs.irBuilder == nullptr) {
    return Value<Float4>();
  }
  return Value<Float4>::Make(parentArgs.irBuilder,
                             emitChildIR(childIndex, std::move(debugName), parentArgs,
                                         inputColor.id(), coordinate.id()));
}

Value<Float2> FragmentProcessor::childCoord2D(size_t childIndex, size_t coordIndex,
                                              EmitArgs& parentArgs) const {
  auto* ir = parentArgs.irBuilder;
  if (ir == nullptr) {
    return Value<Float2>();
  }
  if (childIndex >= numChildProcessors() || parentArgs.transformedCoords == nullptr) {
    ir->ReportMissing("child transformed coordinate");
    return Value<Float2>();
  }
  const auto childCoords = parentArgs.transformedCoords->childInputs(childIndex);
  if (coordIndex >= childCoords.count()) {
    ir->ReportMissing("child transformed coordinate");
    return Value<Float2>();
  }
  const auto& coord = childCoords[coordIndex];
  if (coord.type() != SLType::Float2) {
    ir->MarkFailed("the child coordinate is not a vec2");
    return Value<Float2>();
  }
  return Value<Float2>::Make(ir, coord.value());
}

}  // namespace tgfx
