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

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tgfx {

class Window;

/**
 * Result of a completion notification requested for a Recording.
 */
enum class RecordingCompletionStatus {
  /** The backend confirmed that the target command buffer executed successfully. */
  Completed,
  /** The backend reported an execution or notification failure. */
  Error,
  /** The backend reported queue progress, without confirming that the target executed successfully. */
  QueueProgress,
};

/**
 * Execution or queue progress notification for a Recording, with error details when available.
 */
struct RecordingCompletionResult {
  /** The notification status. Only Completed confirms successful execution. */
  RecordingCompletionStatus status = RecordingCompletionStatus::Error;
  /** The native error domain, or an empty string if unavailable. */
  std::string errorDomain;
  /** The native error or status code, or zero if unavailable. */
  int64_t errorCode = 0;
  /** A human-readable error description, or an empty string if unavailable. */
  std::string errorMessage;
};

/**
 * Receives the completion notification for a submitted Recording. See Context::submit() for
 * backend guarantees, threading, and lifetime requirements.
 */
using RecordingCompletion = std::function<void(RecordingCompletionResult)>;

/**
 * Recording represents a snapshot of rendering commands that have been flushed from a Context but
 * not yet submitted to the GPU. This allows for deferred submission, giving applications control
 * over when GPU work is actually queued for execution. A Recording can be submitted to the GPU via
 * Context::submit().
 * Note: If multiple Recording objects are created, submitting a later Recording will force all
 * earlier Recordings to be submitted first, maintaining the correct rendering order.
 * A Recording keeps the windows it rendered to alive until it is submitted or released.
 */
class Recording {
 private:
  Recording(uint32_t contextID, uint32_t drawingBufferID, uint64_t generation,
            std::vector<std::shared_ptr<Window>> retainedWindows)
      : contextID(contextID), drawingBufferID(drawingBufferID), generation(generation),
        retainedWindows(std::move(retainedWindows)) {
  }

  uint32_t contextID = 0;
  uint32_t drawingBufferID = 0;
  uint64_t generation = 0;
  std::vector<std::shared_ptr<Window>> retainedWindows = {};

  friend class Context;
};
}  // namespace tgfx
