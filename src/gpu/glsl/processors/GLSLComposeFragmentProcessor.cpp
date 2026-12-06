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

#include "GLSLComposeFragmentProcessor.h"
#include "gpu/emit/ProgramIREmit.h"

namespace tgfx {
PlacementPtr<FragmentProcessor> ComposeFragmentProcessor::Make(
    BlockAllocator* allocator, std::vector<PlacementPtr<FragmentProcessor>> processors) {
  if (processors.empty()) {
    return nullptr;
  }
  return allocator->make<GLSLComposeFragmentProcessor>(std::move(processors));
}

GLSLComposeFragmentProcessor::GLSLComposeFragmentProcessor(
    std::vector<PlacementPtr<FragmentProcessor>> processors)
    : ComposeFragmentProcessor(std::move(processors)) {
}

void GLSLComposeFragmentProcessor::emitCode(EmitArgs& args) const {
  // The children chain through their predecessors: the first guy's input might be nil, and each
  // later child reads the previous child's output. The text route threads that through an alias
  // name; the IR route threads the child output value itself.
  auto& e = args.emit;
  // A compose at the head of a chain has no input color; the text route treats that as white,
  // so the IR names the same constant.
  const size_t last = numChildProcessors() - 1;
  ValueID inputValue = emitChildIR(0, "out0", args, e.inputOrWhite().id());
  for (size_t i = 1; i < last; ++i) {
    inputValue = emitChildIR(i, "out" + std::to_string(i), args, inputValue);
  }
  e.out(Value<Float4>::Make(e.ir, emitChildIR(last, "outLast", args, inputValue)));
}
}  // namespace tgfx
