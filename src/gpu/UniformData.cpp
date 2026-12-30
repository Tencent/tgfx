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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include "UniformData.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include "core/utils/Log.h"
#include "gpu/ir/ProgramIR.h"

namespace tgfx {
namespace {

// A short linear scan is cheaper for the usual one or two processors sharing a name.
constexpr size_t LINEAR_OWNER_LIMIT = 32;

#if DEBUG
// Test seam: set through SetInjectWriteFailureForTesting and loaded once per upload, so the
// per-draw path never reads the environment.
std::atomic<bool> gInjectWriteFailure = {false};
#endif

bool UnwrittenMemberLess(const UniformData::UnwrittenMember& left,
                         const UniformData::UnwrittenMember& right) {
  if (left.owner != right.owner) {
    return left.owner < right.owner;
  }
  return left.baseName < right.baseName;
}

}  // namespace

std::unique_ptr<UniformData> UniformData::Make(const InterfaceIR& interface, ShaderStage stage) {
  const UniformBlockIR* block = nullptr;
  for (const auto& candidate : interface.uniformBlocks) {
    if (candidate.stage != stage) {
      continue;
    }
    if (block != nullptr) {
      // More than one block per stage needs a per-block name mapping the upload does not have;
      // reject instead of silently picking the first.
      LOGE("UniformData::Make(): the stage declares more than one uniform block");
      return nullptr;
    }
    block = &candidate;
  }
  if (block == nullptr) {
    return nullptr;
  }
  auto data = std::unique_ptr<UniformData>(new UniformData());
  data->bufferSize = block->size;
  for (const auto& uniform : interface.uniforms) {
    if (uniform.stage != stage || uniform.size == 0) {
      continue;
    }
    DEBUG_ASSERT(uniform.offset + uniform.size <= block->size);
    // Several processors may declare the same base name; the owner tells their entries apart.
    ++data->memberCount;
    data->byBaseName[uniform.baseName].push_back({uniform.owner, uniform.offset, uniform.size});
  }
  for (auto& entry : data->byBaseName) {
    auto& fields = entry.second;
    if (fields.size() > LINEAR_OWNER_LIMIT) {
      std::stable_sort(fields.begin(), fields.end(), Field::LessByOwner);
    }
  }
  return data;
}

void UniformData::setBuffer(void* buffer) {
  _buffer = static_cast<uint8_t*>(buffer);
  uploadError = false;
#if DEBUG
  failureDetail.clear();
  injectWriteFailure = gInjectWriteFailure.load();
#endif
  writtenCount = 0;
  // Only walk the table on wraparound. Zero marks a field that has never been written.
  if (++upload == 0) {
    for (auto& entry : byBaseName) {
      for (auto& field : entry.second) {
        field.lastUpload = 0;
      }
    }
    upload = 1;
  }
}

#if DEBUG
void UniformData::SetInjectWriteFailureForTesting(bool enabled) {
  gInjectWriteFailure.store(enabled);
}
#endif

bool UniformData::hasUnwrittenMembers() const {
  return writtenCount != memberCount;
}

void UniformData::setOwner(uint32_t newOwner) {
  owner = newOwner;
}

bool UniformData::hasUploadError() const {
  return uploadError;
}

std::vector<UniformData::UnwrittenMember> UniformData::unwrittenMembers() const {
  std::vector<UnwrittenMember> members = {};
  for (const auto& [baseName, fields] : byBaseName) {
    for (const auto& field : fields) {
      if (field.lastUpload != upload) {
        UnwrittenMember member = {};
        member.owner = field.owner;
        member.baseName = baseName;
        members.push_back(member);
      }
    }
  }
  std::sort(members.begin(), members.end(), UnwrittenMemberLess);
  return members;
}

#if DEBUG
std::string UniformData::describeFailure(const std::string& baseName, const Field* field,
                                         size_t size) const {
  const auto prefix = "the uniform '" + baseName + "' ";
  if (_buffer == nullptr) {
    return prefix + "has no backing store";
  }
  if (field == nullptr) {
    std::string known;
    for (const auto& entry : byBaseName) {
      if (!known.empty()) {
        known += ",";
      }
      known += entry.first;
    }
    return prefix + "has no member owned by " + std::to_string(owner) + " (known: " + known + ")";
  }
  if (size != field->size) {
    return prefix + "wrote " + std::to_string(size) + " bytes into " + std::to_string(field->size);
  }
  return prefix + "was injected to fail";
}
#endif

void UniformData::onSetData(const std::string& baseName, const void* data, size_t size) {
  auto* field = _buffer ? findField(baseName) : nullptr;
  // A short write would leave bytes from the previous draw in the mapped buffer.
  bool failed = field == nullptr || size != field->size;
#if DEBUG
  failed = failed || injectWriteFailure;
  if (failed && !uploadError) {
    failureDetail = describeFailure(baseName, field, size);
  }
#endif
  if (failed) {
    uploadError = true;
    return;
  }
  memcpy(_buffer + field->offset, data, size);
  if (field->lastUpload != upload) {
    field->lastUpload = upload;
    ++writtenCount;
  }
}

UniformData::Field* UniformData::findField(const std::string& baseName) {
  const auto iter = byBaseName.find(baseName);
  if (iter == byBaseName.end()) {
    return nullptr;
  }
  auto& fields = iter->second;
  if (fields.size() > LINEAR_OWNER_LIMIT) {
    auto found = std::lower_bound(fields.begin(), fields.end(), owner, Field::BeforeOwner);
    return found != fields.end() && found->owner == owner ? &*found : nullptr;
  }
  for (auto& field : fields) {
    if (field.owner == owner) {
      return &field;
    }
  }
  return nullptr;
}

}  // namespace tgfx
