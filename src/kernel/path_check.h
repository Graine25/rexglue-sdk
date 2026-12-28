/**
 * @file        kernel/path_check.h
 * @brief       Character checks for NT paths
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string>
#include <string_view>

#include <rex/types.h>

namespace rex::kernel {

enum class PathUse : u8 {
  kExisting,
  kPattern,
  kNewName,
};

inline bool IsValidPath(std::string_view path, PathUse use) {
  bool got_asterisk = false;
  for (const char c : path) {
    if (c <= 31 || c >= 127) {
      return false;
    }
    if (got_asterisk) {
      if (c != '.') {
        return false;
      }
      got_asterisk = false;
    }
    switch (c) {
      case '"':
      case '+':
      case ',':
      case '<':
      case '>':
      case '|':
        return false;
      case ';':
      case '=':
        if (use == PathUse::kNewName) {
          return false;
        }
        break;
      case '*':
        if (use != PathUse::kPattern) {
          return false;
        }
        got_asterisk = true;
        break;
      case '?':
        if (use != PathUse::kPattern) {
          return false;
        }
        break;
      default:
        break;
    }
  }
  return true;
}

inline std::string StripDosDevicePrefix(std::string path) {
  if (path.starts_with("\\??\\")) {
    path.erase(0, 4);
  }
  return path;
}

}  // namespace rex::kernel
