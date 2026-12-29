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

#include "GLSLXfermodeFragmentProcessor.h"
#include "gpu/glsl/GLSLBlend.h"
#include "gpu/processors/ConstColorProcessor.h"

namespace tgfx {
PlacementPtr<FragmentProcessor> XfermodeFragmentProcessor::MakeFromTwoProcessors(
    BlockAllocator* allocator, PlacementPtr<FragmentProcessor> src,
    PlacementPtr<FragmentProcessor> dst, BlendMode mode) {
  if (src == nullptr && dst == nullptr) {
    return nullptr;
  }
  switch (mode) {
    case BlendMode::Clear:
      return ConstColorProcessor::Make(allocator, PMColor::Transparent(), InputMode::Ignore);
    case BlendMode::Src:
      return src;
    case BlendMode::Dst:
      return dst;
    default:
      auto child = src && dst ? Child::TwoChild : (src ? Child::SrcChild : Child::DstChild);
      return allocator->make<GLSLXfermodeFragmentProcessor>(std::move(src), std::move(dst), mode,
                                                            child);
  }
}

PlacementPtr<FragmentProcessor> XfermodeFragmentProcessor::MakeWithSharedInput(
    BlockAllocator* allocator, BlendMode mode, PlacementPtr<FragmentProcessor> src,
    PlacementPtr<FragmentProcessor> dst) {
  if (src == nullptr) {
    return nullptr;
  }
  if (mode == BlendMode::Clear || mode == BlendMode::Src || mode == BlendMode::Dst) {
    return MakeFromTwoProcessors(allocator, std::move(src), std::move(dst), mode);
  }
  auto child = dst ? Child::SharedBoth : Child::SharedSrc;
  return allocator->make<GLSLXfermodeFragmentProcessor>(std::move(src), std::move(dst), mode,
                                                        child);
}

GLSLXfermodeFragmentProcessor::GLSLXfermodeFragmentProcessor(PlacementPtr<FragmentProcessor> src,
                                                             PlacementPtr<FragmentProcessor> dst,
                                                             BlendMode mode, Child child)
    : XfermodeFragmentProcessor(std::move(src), std::move(dst), mode, child) {
}

void GLSLXfermodeFragmentProcessor::emitCode(EmitArgs& args) const {
  auto fragBuilder = args.fragBuilder;
  std::string coverage = "vec4(1.0)";
  if (child == Child::SharedSrc || child == Child::SharedBoth) {
    std::string srcColor = "xfer_src";
    emitChild(0, args.inputColor, &srcColor, args, args.coordFunc);
    std::string dstColor = args.inputColor;
    if (child == Child::SharedBoth) {
      dstColor = "xfer_dst";
      emitChild(1, args.inputColor, &dstColor, args, args.coordFunc);
    }
    AppendMode(fragBuilder, srcColor, coverage, dstColor, args.outputColor, mode, false);
  } else if (child == Child::TwoChild) {
    std::string inputColor = "inputColor";
    fragBuilder->codeAppendf("vec4 inputColor = vec4(%s.rgb, 1.0);", args.inputColor.c_str());
    std::string srcColor = "xfer_src";
    emitChild(0, inputColor, &srcColor, args);
    std::string dstColor = "xfer_dst";
    emitChild(1, inputColor, &dstColor, args);
    fragBuilder->codeAppendf("// Compose Xfer Mode: %s\n", BlendModeName(mode));
    AppendMode(fragBuilder, srcColor, coverage, dstColor, args.outputColor, mode, false);
    // re-multiply the output color by the input color's alpha
    fragBuilder->codeAppendf("%s *= %s.a;", args.outputColor.c_str(), args.inputColor.c_str());
  } else {
    std::string childColor = "child";
    emitChild(0, &childColor, args);
    // emit blend code
    fragBuilder->codeAppendf("// Compose Xfer Mode: %s\n", BlendModeName(mode));
    if (child == XfermodeFragmentProcessor::Child::DstChild) {
      AppendMode(fragBuilder, args.inputColor, coverage, childColor, args.outputColor, mode, false);
    } else {
      AppendMode(fragBuilder, childColor, coverage, args.inputColor, args.outputColor, mode, false);
    }
  }
}
}  // namespace tgfx
