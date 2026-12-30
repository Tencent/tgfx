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
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace tgfx {
struct GeneratedFile {
  std::filesystem::path path;
  const std::string& bytes;
};

namespace file_writer {
namespace fs = std::filesystem;
struct Change {
  fs::path target, temp, backup;
  bool existed = false;
  bool published = false;
};

inline bool Finish(const std::vector<Change>& changes, bool success, std::string* error) {
  for (auto it = changes.rbegin(); it != changes.rend(); ++it) {
    std::error_code ignored;
    fs::remove(it->temp, ignored);
    if (!success && it->published) {
      std::error_code restore;
      if (it->existed) fs::rename(it->backup, it->target, restore);
      else
        fs::remove(it->target, restore);
      if (restore) {
        *error += "; cannot restore " + it->target.string() + ": " + restore.message();
        continue;
      }
    }
    if (it->existed) fs::remove(it->backup, ignored);
  }
  return success;
}
}  // namespace file_writer

// One writer per build directory. Stage the complete change set before the first rename.
// A failed rename rolls back in reverse order. The build stamp handles process interruption.
inline bool PublishFiles(std::initializer_list<GeneratedFile> files, std::string* error) {
  namespace fs = std::filesystem;
  std::vector<file_writer::Change> changes;
  const auto suffix =
      ".tmp." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
  std::error_code ec;
  for (const auto& file : files) {
    const auto& path = file.path;
    const auto name = path.string();
    bool exists = fs::exists(path, ec);
    if (ec || (exists && !fs::is_regular_file(fs::symlink_status(path, ec)))) {
      *error = "invalid output path " + name;
      return file_writer::Finish(changes, false, error);
    }
    for (const auto& other : files) {
      if (&other == &file) break;
      if (other.path.lexically_normal() == path.lexically_normal()) {
        *error = "duplicate output " + name;
        return file_writer::Finish(changes, false, error);
      }
    }
    if (exists) {
      std::ifstream input(path, std::ios::binary);
      if (!input) {
        *error = "cannot read " + name;
        return file_writer::Finish(changes, false, error);
      }
      std::string current((std::istreambuf_iterator<char>(input)),
                          std::istreambuf_iterator<char>());
      if (current == file.bytes) continue;
    }
    changes.push_back({path, name + suffix, name + suffix + ".bak", exists});
    const auto& change = changes.back();
    std::ofstream out(change.temp, std::ios::binary);
    out.write(file.bytes.data(), static_cast<std::streamsize>(file.bytes.size()));
    out.flush();
    out.close();
    if (!out) {
      *error = "cannot write " + change.temp.string();
      return file_writer::Finish(changes, false, error);
    }
    if (exists && !fs::copy_file(path, change.backup, ec)) {
      *error = "cannot back up " + name + ": " + ec.message();
      return file_writer::Finish(changes, false, error);
    }
  }
  for (auto& change : changes) {
    fs::rename(change.temp, change.target, ec);
    if (ec) {
      *error = "cannot publish " + change.target.string() + ": " + ec.message();
      return file_writer::Finish(changes, false, error);
    }
    change.published = true;
  }
  return file_writer::Finish(changes, true, error);
}
}  // namespace tgfx
