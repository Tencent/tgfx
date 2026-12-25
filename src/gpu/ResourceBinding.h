/////////////////////////////////////////////////////////////////////////////////////////////////
//
//  Tencent is pleased to support the open source community by making tgfx available.
//
//  Copyright (C) 2026 Tencent. All rights reserved.
//
//  Licensed under the BSD 3-Clause License (the "License"); you may not use this file except
//  in compliance with the License. You may obtain a copy of the License at
//
//      https://opensource.org/licenses/BSD-3-Clause
//
//  unless required by applicable law or agreed to in writing, software distributed under the
//  License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the License.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <memory>
#include <utility>

namespace tgfx {
class ResourceAllocator;
class ResourceBindingBase;

// Bindings are embedded members. Owners stay at a fixed address in the drawing allocator.
// Linking a member does not retain a second reference to its proxy or allocate a list node.
class ResourceOwner {
 public:
  void gatherResources(ResourceAllocator* resources) const;

 protected:
  ResourceOwner() = default;
  virtual ~ResourceOwner() = default;
  ResourceOwner(const ResourceOwner&) = delete;
  ResourceOwner& operator=(const ResourceOwner&) = delete;

 private:
  // Only containers traverse children. Leaf types declare their dependencies as members.
  virtual void gatherChildren(ResourceAllocator*) const {
  }

  ResourceBindingBase* bindings = nullptr;
  friend class ResourceBindingBase;
};

class ResourceBindingBase {
 protected:
  virtual ~ResourceBindingBase() = default;
  explicit ResourceBindingBase(ResourceOwner* owner) : next(owner->bindings) {
    owner->bindings = this;
  }
  ResourceBindingBase(const ResourceBindingBase&) = delete;
  ResourceBindingBase& operator=(const ResourceBindingBase&) = delete;

 private:
  virtual void gather(ResourceAllocator* resources) const = 0;
  ResourceBindingBase* const next;
  friend class ResourceOwner;
};

// Read the current value at flush so replacements made during recording are reflected in the plan.
template <typename T>
class ResourceSlot : private ResourceBindingBase {
 public:
  explicit ResourceSlot(ResourceOwner* owner, T value = {})
      : ResourceBindingBase(owner), value(std::move(value)) {
  }

  T value;

 private:
  void gather(ResourceAllocator* resources) const override;
};

template <typename T>
class ResourceBinding final : private ResourceSlot<std::shared_ptr<T>> {
 public:
  using ResourceSlot<std::shared_ptr<T>>::ResourceSlot;

  ResourceBinding& operator=(std::shared_ptr<T> proxy) {
    this->value = std::move(proxy);
    return *this;
  }

  const std::shared_ptr<T>& shared() const {
    return this->value;
  }

  T* get() const {
    return this->value.get();
  }

  T* operator->() const {
    return get();
  }

  explicit operator bool() const {
    return get() != nullptr;
  }

  bool operator==(std::nullptr_t) const {
    return get() == nullptr;
  }

  bool operator!=(std::nullptr_t) const {
    return get() != nullptr;
  }
};
}  // namespace tgfx
