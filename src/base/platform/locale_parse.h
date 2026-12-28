/**
 * @file        base/platform/locale_parse.h
 * @brief       Parsing of locale tags and the POSIX locale environment
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <optional>
#include <string_view>
#include <vector>

#include <rex/platform.h>
#include <rex/platform/locale.h>

namespace rex::platform::detail {

[[nodiscard]] REX_API std::optional<HostLocale> ParseLocaleTag(std::string_view tag);

[[nodiscard]] REX_API std::vector<HostLocale> ParseLocaleEnvironment(std::string_view language,
                                                                     std::string_view lc_all,
                                                                     std::string_view lc_messages,
                                                                     std::string_view lang);

}  // namespace rex::platform::detail
