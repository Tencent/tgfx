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
//  Unless required by applicable law or agreed to in writing, software distributed under the
//  license is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND, either express
//  or implied. see the license for the specific language governing permissions and limitations
//  under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#include <memory>
#include "gpu/GlobalCache.h"
#include "gtest/gtest.h"

namespace tgfx {

namespace {
std::shared_ptr<Program> MakeIdleProgram() {
  // The cache tests exercise the bookkeeping only: a program without a pipeline and uniform data
  // is enough to own a cache entry.
  return std::make_shared<Program>(nullptr, nullptr, nullptr);
}

BytesKey ProgramKeyOf(uint32_t value) {
  BytesKey key = {};
  key.write(value);
  return key;
}
}  // namespace

TEST(ProgramCacheTest, ARepeatedKeyReplacesTheCachedProgram) {
  GlobalCache cache(nullptr);
  const auto key = ProgramKeyOf(1);
  auto first = MakeIdleProgram();
  auto second = MakeIdleProgram();
  cache.addProgram(key, first);
  // A second insert under the same key must replace the entry instead of leaving the old program
  // in the eviction list, or a later eviction would erase the new entry.
  cache.addProgram(key, second);
  auto cached = cache.findProgram(key);
  ASSERT_NE(cached, nullptr);
  EXPECT_EQ(cached.get(), second.get());
}

TEST(ProgramCacheTest, AFailedKeyIsRememberedUntilTheCacheIsCleared) {
  GlobalCache cache(nullptr);
  const auto key = ProgramKeyOf(7);
  EXPECT_FALSE(cache.isProgramFailed(key));
  cache.markProgramFailed(key);
  EXPECT_TRUE(cache.isProgramFailed(key));
  EXPECT_EQ(cache.programStats().failedHits, 1u);
  // A successful build for the same key supersedes the negative entry.
  cache.addProgram(key, MakeIdleProgram());
  EXPECT_FALSE(cache.isProgramFailed(key));
  cache.markProgramFailed(key);
  cache.clearPrograms();
  EXPECT_FALSE(cache.isProgramFailed(key));
}

TEST(ProgramCacheTest, DeviceLossDropsTheCachedProgramsAndFailures) {
  GlobalCache cache(nullptr);
  const auto key = ProgramKeyOf(3);
  cache.addProgram(key, MakeIdleProgram());
  cache.markProgramFailed(ProgramKeyOf(5));
  cache.onDeviceLost();
  EXPECT_EQ(cache.findProgram(key), nullptr);
  EXPECT_FALSE(cache.isProgramFailed(ProgramKeyOf(5)));
}

}  // namespace tgfx
