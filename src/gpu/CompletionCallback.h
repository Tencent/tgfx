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
//  license is distributed on an "as is" basis, without warranties or conditions of any kind,
//  either express or implied. see the license for the specific language governing permissions
//  and limitations under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <functional>
#include <utility>

namespace tgfx {

/**
 * Owns a completion callback and guarantees that it is invoked exactly once. The callback runs
 * when invoke() is called or, if the guard is destroyed first, when it is destroyed.
 */
class CompletionCallback {
 public:
  CompletionCallback() = default;

  explicit CompletionCallback(std::function<void()> callback) : callback(std::move(callback)) {
  }

  CompletionCallback(CompletionCallback&& other) noexcept : callback(std::move(other.callback)) {
    other.callback = nullptr;
  }

  CompletionCallback& operator=(CompletionCallback&& other) noexcept {
    if (this != &other) {
      invoke();
      callback = std::move(other.callback);
      other.callback = nullptr;
    }
    return *this;
  }

  CompletionCallback(const CompletionCallback&) = delete;
  CompletionCallback& operator=(const CompletionCallback&) = delete;

  explicit operator bool() const {
    return callback != nullptr;
  }

  void invoke() {
    if (callback != nullptr) {
      auto current = std::move(callback);
      callback = nullptr;
      current();
    }
  }

  std::function<void()> release() {
    auto current = std::move(callback);
    callback = nullptr;
    return current;
  }

  ~CompletionCallback() {
    invoke();
  }

 private:
  std::function<void()> callback = nullptr;
};

}  // namespace tgfx
