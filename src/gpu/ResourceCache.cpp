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

#include "gpu/ResourceCache.h"
#include <algorithm>
#include <unordered_map>
#include "core/utils/Log.h"
#include "gpu/UniqueDomain.h"
#include "gpu/resources/Resource.h"
#include "tgfx/gpu/GPU.h"

namespace tgfx {
static constexpr size_t MAX_EXPIRATION_FRAMES = 1000000;  // About 4.5 hours at 60 FPS
static constexpr size_t SCRATCH_EXPIRATION_FRAMES = 2;

ResourceCache::ResourceCache(Context* context) : context(context) {
}

ResourceCache::~ResourceCache() {
  releaseAll();
}

bool ResourceCache::empty() const {
  return nonpurgeableResources.empty() && purgeHead == InvalidSlot;
}

void ResourceCache::setCacheLimit(size_t bytesLimit) {
  if (maxBytes == bytesLimit) {
    return;
  }
  maxBytes = bytesLimit;
  purgeAsNeeded();
}

void ResourceCache::setExpirationFrames(size_t frames) {
  if (frames > MAX_EXPIRATION_FRAMES) {
    frames = MAX_EXPIRATION_FRAMES;
  }
  if (_expirationFrames == frames) {
    return;
  }
  _expirationFrames = frames;
  while (frameTimes.size() > _expirationFrames + 1) {
    frameTimes.pop_front();
  }
  purgeAsNeeded();
}

void ResourceCache::purgeNotUsedSince(std::chrono::steady_clock::time_point purgeTime) {
  processUnreferencedResources();
  purgeResourcesByLRU(false, [&](std::chrono::steady_clock::time_point lastUsed) {
    return lastUsed > purgeTime;
  });
}

bool ResourceCache::purgeUntilMemoryTo(size_t bytesLimit) {
  processUnreferencedResources();
  purgeResourcesByLRU(false, [&](std::chrono::steady_clock::time_point) {
    return totalBytes <= bytesLimit;
  });
  return totalBytes <= bytesLimit;
}

void ResourceCache::syncFrameTime() {
  currentFrameTime = context->gpu()->queue()->frameTime();
}

void ResourceCache::recordFrameAndPurge() {
  frameTimes.push_back(currentFrameTime);
  if (frameTimes.size() > _expirationFrames + 1) {
    frameTimes.pop_front();
  }
  purgeAsNeeded();
}

void ResourceCache::purgeAsNeeded() {
  processUnreferencedResources();
  if (frameTimes.size() > _expirationFrames) {
    auto purgeTime = frameTimes[frameTimes.size() - _expirationFrames - 1];
    purgeResourcesByLRU(false, [&](std::chrono::steady_clock::time_point lastUsed) {
      return lastUsed > purgeTime && totalBytes <= maxBytes;
    });
  } else {
    purgeResourcesByLRU(false, [&](std::chrono::steady_clock::time_point) {
      return totalBytes <= maxBytes;
    });
  }
  if (frameTimes.size() > SCRATCH_EXPIRATION_FRAMES) {
    auto purgeTime = frameTimes[frameTimes.size() - SCRATCH_EXPIRATION_FRAMES - 1];
    purgeResourcesByLRU(true, [&](std::chrono::steady_clock::time_point lastUsed) {
      return lastUsed > purgeTime;
    });
  }
}

template <typename Satisfied>
void ResourceCache::purgeResourcesByLRU(bool scratchResourceOnly, Satisfied satisfied) {
  uint32_t slot = purgeHead;
  while (slot != InvalidSlot) {
    const uint32_t nextSlot = purgeEntries[slot].next;
    const auto lastUsedTime = purgeEntries[slot].lastUsedTime;
    if (satisfied(lastUsedTime)) {
      break;
    }
    const auto* domain = purgeEntries[slot].domain;
    const bool external = domain != nullptr && domain->useCount() > 1;
    if (scratchResourceOnly && external) {
      slot = nextSlot;
      continue;
    }
    if (!scratchResourceOnly && external && purgeEntries[slot].hasScratchKey) {
      auto* resource = purgeEntries[slot].resource;
      removeUniqueKey(resource);
      resource->lastUsedTime = currentFrameTime;
      purgeEntries[slot].lastUsedTime = currentFrameTime;
      movePurgeEntryToTail(slot);
      slot = nextSlot;
      continue;
    }
    auto* resource = purgeEntries[slot].resource;
    removePurgeableEntry(resource);
    purgeableBytes -= resource->memoryUsage();
    removeResource(resource);
    slot = nextSlot;
  }
}

void ResourceCache::processUnreferencedResources() {
  while (auto resource = static_cast<Resource*>(returnQueue->dequeue())) {
    DEBUG_ASSERT(resource->isPurgeable());
    RemoveFromList(nonpurgeableResources, resource);
    if (!resource->scratchKey.empty() || resource->hasExternalReferences()) {
      resource->lastUsedTime = currentFrameTime;
      addPurgeableResource(resource);
      purgeableBytes += resource->memoryUsage();
    } else {
      removeResource(resource);
    }
  }
}

void ResourceCache::addPurgeableResource(Resource* resource) {
  uint32_t slot;
  if (!freePurgeSlots.empty()) {
    slot = freePurgeSlots.back();
    freePurgeSlots.pop_back();
  } else {
    slot = static_cast<uint32_t>(purgeEntries.size());
    purgeEntries.emplace_back();
  }
  resource->purgeSlot = slot;
  auto& entry = purgeEntries[slot];
  entry.resource = resource;
  entry.domain = resource->uniqueKey.uniqueDomain;
  entry.lastUsedTime = resource->lastUsedTime;
  entry.hasScratchKey = !resource->scratchKey.empty();
  appendPurgeEntry(slot);
}

void ResourceCache::removePurgeableEntry(Resource* resource) {
  const uint32_t slot = resource->purgeSlot;
  if (slot == InvalidSlot) {
    return;
  }
  unlinkPurgeEntry(slot);
  auto& entry = purgeEntries[slot];
  entry.resource = nullptr;
  entry.domain = nullptr;
  entry.hasScratchKey = false;
  resource->purgeSlot = InvalidSlot;
  freePurgeSlots.push_back(slot);
}

void ResourceCache::unlinkPurgeEntry(uint32_t slot) {
  auto& entry = purgeEntries[slot];
  if (entry.prev != InvalidSlot) {
    purgeEntries[entry.prev].next = entry.next;
  } else {
    purgeHead = entry.next;
  }
  if (entry.next != InvalidSlot) {
    purgeEntries[entry.next].prev = entry.prev;
  } else {
    purgeTail = entry.prev;
  }
  entry.prev = InvalidSlot;
  entry.next = InvalidSlot;
}

void ResourceCache::appendPurgeEntry(uint32_t slot) {
  auto& entry = purgeEntries[slot];
  entry.prev = purgeTail;
  entry.next = InvalidSlot;
  if (purgeTail != InvalidSlot) {
    purgeEntries[purgeTail].next = slot;
  } else {
    purgeHead = slot;
  }
  purgeTail = slot;
}

void ResourceCache::movePurgeEntryToTail(uint32_t slot) {
  if (slot == purgeTail) {
    return;
  }
  unlinkPurgeEntry(slot);
  appendPurgeEntry(slot);
}

void ResourceCache::syncPurgeEntryDomain(Resource* resource) {
  if (resource->purgeSlot != InvalidSlot) {
    purgeEntries[resource->purgeSlot].domain = resource->uniqueKey.uniqueDomain;
  }
}

void ResourceCache::releaseAll() {
  for (auto& resource : nonpurgeableResources) {
    // Note that we don't delete the resource here, because it may still be referenced externally.
    resource->context = nullptr;
  }
  nonpurgeableResources.clear();
  for (auto& entry : purgeEntries) {
    if (entry.resource != nullptr) {
      delete entry.resource;
    }
  }
  purgeEntries.clear();
  freePurgeSlots.clear();
  purgeHead = InvalidSlot;
  purgeTail = InvalidSlot;
  returnQueue = ReturnQueue::Make();
  scratchKeyMap.clear();
  uniqueKeyMap.clear();
  purgeableBytes = 0;
  totalBytes = 0;
}

std::shared_ptr<Resource> ResourceCache::findScratchResource(const ScratchKey& scratchKey) {
  auto result = scratchKeyMap.find(scratchKey);
  if (result == scratchKeyMap.end()) {
    return nullptr;
  }
  auto completed = context->gpu()->queue()->completedFrameTime();
  auto& list = result->second;
  size_t index = 0;
  bool found = false;
  for (auto& resource : list) {
    if (resource->isPurgeable() && !resource->hasExternalReferences() &&
        resource->lastUsedTime <= completed) {
      found = true;
      break;
    }
    index++;
  }
  if (!found) {
    return nullptr;
  }
  auto resource = list[index];
  return refResource(resource);
}

std::shared_ptr<Resource> ResourceCache::findUniqueResource(const UniqueKey& uniqueKey) {
  auto resource = getUniqueResource(uniqueKey);
  if (resource == nullptr) {
    return nullptr;
  }
  return refResource(resource);
}

bool ResourceCache::hasUniqueResource(const UniqueKey& uniqueKey) {
  return getUniqueResource(uniqueKey) != nullptr;
}

Resource* ResourceCache::getUniqueResource(const UniqueKey& uniqueKey) {
  if (uniqueKey.empty()) {
    return nullptr;
  }
  auto result = uniqueKeyMap.find(uniqueKey);
  if (result == uniqueKeyMap.end()) {
    return nullptr;
  }
  auto resource = result->second;
  if (!resource->hasExternalReferences()) {
    uniqueKeyMap.erase(result);
    resource->uniqueKey = {};
    syncPurgeEntryDomain(resource);
    return nullptr;
  }
  return resource;
}

void ResourceCache::AddToList(std::list<Resource*>& list, Resource* resource) {
  list.push_back(resource);
  resource->cachedList = &list;
  resource->cachedPosition = --list.end();
}

void ResourceCache::RemoveFromList(std::list<Resource*>& list, Resource* resource) {
  list.erase(resource->cachedPosition);
  resource->cachedList = nullptr;
}

void ResourceCache::changeUniqueKey(Resource* resource, const UniqueKey& uniqueKey) {
  auto result = uniqueKeyMap.find(uniqueKey);
  if (result != uniqueKeyMap.end()) {
    result->second->removeUniqueKey();
  }
  if (!resource->uniqueKey.empty()) {
    uniqueKeyMap.erase(resource->uniqueKey);
  }
  resource->uniqueKey = uniqueKey;
  uniqueKeyMap[uniqueKey] = resource;
  syncPurgeEntryDomain(resource);
}

void ResourceCache::removeUniqueKey(Resource* resource) {
  uniqueKeyMap.erase(resource->uniqueKey);
  resource->uniqueKey = {};
  syncPurgeEntryDomain(resource);
}

std::shared_ptr<Resource> ResourceCache::addResource(Resource* resource,
                                                     const ScratchKey& scratchKey) {
  resource->context = context;
  resource->scratchKey = scratchKey;
  if (!resource->scratchKey.empty()) {
    scratchKeyMap[resource->scratchKey].push_back(resource);
  }
  totalBytes += resource->memoryUsage();
  AddToList(nonpurgeableResources, resource);
  auto reference = std::static_pointer_cast<Resource>(returnQueue->makeShared(resource));
  reference->weakThis = reference;
  return reference;
}

std::shared_ptr<Resource> ResourceCache::refResource(Resource* resource) {
  if (auto reference = resource->weakThis.lock()) {
    return reference;
  }
  processUnreferencedResources();
  DEBUG_ASSERT(resource->purgeSlot != InvalidSlot);
  removePurgeableEntry(resource);
  purgeableBytes -= resource->memoryUsage();
  AddToList(nonpurgeableResources, resource);
  auto reference = std::static_pointer_cast<Resource>(returnQueue->makeShared(resource));
  reference->weakThis = reference;
  return reference;
}

void ResourceCache::removeResource(Resource* resource) {
  if (!resource->uniqueKey.empty()) {
    removeUniqueKey(resource);
  }
  if (!resource->scratchKey.empty()) {
    auto result = scratchKeyMap.find(resource->scratchKey);
    if (result != scratchKeyMap.end()) {
      auto& list = result->second;
      list.erase(std::remove(list.begin(), list.end(), resource), list.end());
      if (list.empty()) {
        scratchKeyMap.erase(resource->scratchKey);
      }
    }
  }
  totalBytes -= resource->memoryUsage();
  delete resource;
}
}  // namespace tgfx
