/**
 * @file        codegen/config_keys.h
 * @brief       Warnings for config keys the loader does not read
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
#include <vector>

#include <toml++/toml.hpp>

namespace rex::codegen {

void CheckConfigKeys(const toml::table& root, std::string_view source,
                     std::vector<std::string>& warnings);

void CheckProjectKeys(const toml::table& project, std::string_view source,
                      std::vector<std::string>& warnings);

}  // namespace rex::codegen
