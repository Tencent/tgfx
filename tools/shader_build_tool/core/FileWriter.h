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
//  license is distributed on an "as is" basis, without warranties of any kind, either express
//  or implied. see the license for the specific language governing permissions and limitations
//  under the license.
//
/////////////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace tgfx {

/// Writes text only when it differs from the file's current content, so an unchanged input leaves
/// the timestamp alone and the build does not recompile consumers for nothing. The write lands in a
/// sibling temporary file that is renamed over the target: a killed or failed write leaves the old
/// file whole, never a truncated one the next build would mistake for fresh output.
inline bool WriteIfChanged(const std::string& path, const std::string& text, std::string* error) {
  std::ifstream existing(path, std::ios::binary);
  if (existing.is_open()) {
    std::string current((std::istreambuf_iterator<char>(existing)),
                        std::istreambuf_iterator<char>());
    existing.close();
    if (current == text) {
      return true;
    }
  }
  const std::string temporary = path + ".tmp";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
      *error = "cannot write " + temporary;
      return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    // The destructor alone cannot report a deferred write or close failure. Commit explicitly so a
    // full disk, a read-only mount or an I/O error never reaches the rename as a successful write.
    out.flush();
    out.close();
    if (out.fail()) {
      *error = "cannot write " + temporary;
      std::error_code ignored;
      std::filesystem::remove(temporary, ignored);
      return false;
    }
  }
  std::error_code renameError;
  std::filesystem::rename(temporary, path, renameError);
  if (renameError) {
    *error = "cannot replace " + path + ": " + renameError.message();
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    return false;
  }
  return true;
}

}  // namespace tgfx
