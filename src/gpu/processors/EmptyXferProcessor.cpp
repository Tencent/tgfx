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

#include "EmptyXferProcessor.h"
#include "gpu/emit/ProgramIREmit.h"
#include "gpu/ir/ProgramIRBuilder.h"

namespace tgfx {

void EmptyXferProcessor::computeProcessorKey(Context*, BytesKey* bytesKey) const {
  bytesKey->write(classID());
}

const EmptyXferProcessor* EmptyXferProcessor::GetInstance() {
  static auto& xferProcessor = *new EmptyXferProcessor();
  return &xferProcessor;
}

void EmptyXferProcessor::emitCode(const EmitArgs& args) const {
  // A draw with no color or coverage processor leaves the corresponding input unset; the text
  // route treats that as white, so the context names the same constant.
  args.ctx.out(args.ctx.inputColorOrWhite() * args.ctx.inputCoverageOrWhite());
}

}  // namespace tgfx
