/**
 * @file        filesystem/wildcard.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's xenia/base/filesystem_wildcard.h (Ben Vanik, 2020).
 */

#pragma once

#include <string>
#include <string_view>

namespace rex::filesystem {

class WildcardMatcher {
 public:
  explicit WildcardMatcher(std::string_view pattern = {});

  [[nodiscard]] bool Match(std::string_view name) const;

 private:
  std::string pattern_;
};

}  // namespace rex::filesystem
