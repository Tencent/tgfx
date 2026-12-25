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
#include <type_traits>
#include <utility>
#include <vector>
#include "gpu/ResourceAllocator.h"

namespace tgfx {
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

  struct Binding {
    virtual void gather(ResourceAllocator* resources) const = 0;
    Binding* next = nullptr;

   protected:
    ~Binding() = default;
  };

  Binding* bindings = nullptr;
  template <typename T, ResourceUsage Usage>
  friend class ResourceMember;
};

// Intrusive nodes are members of the owner and must never move independently.
template <typename T, ResourceUsage Usage = ResourceUsage::Normal>
class ResourceMember final : private ResourceOwner::Binding {
 public:
  explicit ResourceMember(ResourceOwner* owner, T value = {}) : value(std::move(value)) {
    next = owner->bindings;
    owner->bindings = this;
  }
  ResourceMember(const ResourceMember&) = delete;
  ResourceMember& operator=(const ResourceMember&) = delete;

  ResourceMember& operator=(T proxy) {
    value = std::move(proxy);
    return *this;
  }

  const T& shared() const {
    return value;
  }

  auto get() const {
    return value.get();
  }

  auto operator->() const {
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

  T value;

 private:
  void gather(ResourceAllocator* resources) const override {
    gatherValue(resources, value);
  }

  template <typename Proxy>
  struct ProxyVisitor {
    ResourceAllocator* resources;
    const std::shared_ptr<Proxy>& owner;

    // Only real members can supply a stable slot address.
    template <typename Child>
    void operator()(std::shared_ptr<Child> Proxy::*field) const {
      const auto& child = owner.get()->*field;
      resources->addMember(owner, child, &child, Usage);
    }

    // A proxy exposes one resource interface. Wrappers can forward it to another object.
    void asResource(const std::shared_ptr<ResourceProxy>& view) const {
      if (!owner.owner_before(view) && !view.owner_before(owner)) {
        resources->addResource(view, Usage);
      } else {
        resources->addMember(owner, view, owner.get(), Usage);
      }
    }
  };

  template <typename Proxy>
  static void gatherValue(ResourceAllocator* resources, const std::shared_ptr<Proxy>& proxy) {
    if constexpr (std::is_convertible_v<Proxy*, ResourceProxy*>) {
      resources->addResource(proxy, Usage);
    } else if (proxy) {
      proxy->gatherResources(ProxyVisitor<Proxy>{resources, proxy});
    }
  }

  template <typename Proxy>
  static void gatherValue(ResourceAllocator* resources, const std::vector<Proxy>& proxies) {
    for (const auto& proxy : proxies) {
      gatherValue(resources, proxy);
    }
  }

  template <typename Group>
  static void gatherValue(ResourceAllocator* resources, const Group& group) {
    group.gatherResources([&](const auto& proxy) { gatherValue(resources, proxy); });
  }
};

template <typename T, ResourceUsage Usage = ResourceUsage::Normal>
using ResourceBinding = ResourceMember<std::shared_ptr<T>, Usage>;
}  // namespace tgfx
