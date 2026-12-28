/**
 * @file        tests/fixture_dir.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>

#include <rex/platform.h>
#include <rex/platform/file.h>

namespace rex::test {

inline std::filesystem::path GetTestBinaryFolder() {
#if REX_PLATFORM_ANDROID
  return rex::platform::GetLibraryFolder();
#else
  return rex::platform::GetExecutableFolder();
#endif
}

inline std::filesystem::path ResolveTestPath(const std::filesystem::path& path) {
  return path.is_absolute() ? path : GetTestBinaryFolder() / path;
}

inline std::filesystem::path ResolveTestDataPath(const std::filesystem::path& path) {
#if REX_PLATFORM_ANDROID
  return path.is_absolute() ? path : rex::platform::GetAppRoot("unit_tests") / path;
#else
  return ResolveTestPath(path);
#endif
}

inline const std::filesystem::path& GetFixtureFolder() {
  static const std::filesystem::path kFolder = ResolveTestDataPath(REXGLUE_FIXTURE_DIR);
  return kFolder;
}

inline const std::filesystem::path& GetConsoleFixtureFolder() {
  static const std::filesystem::path kFolder = ResolveTestDataPath(REXGLUE_CONSOLE_FIXTURE_DIR);
  return kFolder;
}

}  // namespace rex::test
