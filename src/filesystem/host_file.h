/**
 * @file        filesystem/host_file.h
 * @brief       Positional host file handle and host queries
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's xenia/base/filesystem_win.cc and filesystem_posix.cc
 *              (Ben Vanik, 2020).
 */

#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <rex/filesystem/file_open.h>
#include <rex/platform.h>
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex::filesystem {

#if REX_PLATFORM_WIN32
using NativeHandle = void*;
#else
using NativeHandle = int;
#endif

struct HostFileStat {
  std::filesystem::path name;
  bool directory = false;
  u64 size = 0;
  u64 create_time = 0;
  u64 access_time = 0;
  u64 write_time = 0;
  u64 device = 0;
  u64 inode = 0;
};

class HostFile : public NonCopyable {
  struct Key {};

 public:
  [[nodiscard]] static Result<std::unique_ptr<HostFile>> OpenExisting(
      const std::filesystem::path& path, Access access);

  HostFile(Key key, std::filesystem::path path, NativeHandle native);

  ~HostFile();

  [[nodiscard]] const std::filesystem::path& GetPath() const { return path_; }

  [[nodiscard]] Result<size_t> Read(u64 offset, std::span<u8> buffer);

  [[nodiscard]] Result<size_t> Write(u64 offset, std::span<const u8> buffer);

  [[nodiscard]] Result<void> SetLength(u64 length);

  [[nodiscard]] Result<void> Flush() const;

 private:
  std::filesystem::path path_;
  NativeHandle native_;
};

[[nodiscard]] Result<void> HostCreateNew(const std::filesystem::path& path);

[[nodiscard]] Result<void> HostMove(const std::filesystem::path& from,
                                    const std::filesystem::path& to, bool replace_existing);

[[nodiscard]] std::optional<HostFileStat> HostStat(const std::filesystem::path& path);

[[nodiscard]] std::vector<HostFileStat> HostList(const std::filesystem::path& path);

}  // namespace rex::filesystem
