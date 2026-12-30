/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2025 Tencent. All rights reserved.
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

#include "VertexProvider.h"
#include "core/utils/Log.h"

namespace tgfx {
void VertexProviderTask::onExecute() {
  DEBUG_ASSERT(provider != nullptr);
  provider->getVertices(vertices);
  provider = nullptr;
  vertexReference = nullptr;
}

void VertexProviderTask::onCancel() {
  provider = nullptr;
  vertexReference = nullptr;
}

void VertexProviderTask::CancelAndWait(const std::vector<std::shared_ptr<Task>>& tasks) {
  // Cancel every queued task before waiting for workers that still own vertex storage.
  for (auto& task : tasks) {
    task->cancel();
  }
  for (auto& task : tasks) {
    task->wait();
  }
}

AsyncVertexSource::~AsyncVertexSource() {
  VertexProviderTask::CancelAndWait(tasks);
}

std::shared_ptr<Data> AsyncVertexSource::getData() const {
  for (auto& task : tasks) {
    task->wait();
  }
  return data;
}
}  // namespace tgfx
