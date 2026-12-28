/**
 * @file        shadergen/run_process.h
 * @brief       Runs an executable to its end and captures what it prints
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

namespace rexglue::cli {

struct ProcessResult {
  bool started = false;
  bool timed_out = false;
  bool crashed = false;
  long status = 0;
  std::string output;
  std::string error;
};

[[nodiscard]] ProcessResult RunProcess(const std::filesystem::path& executable,
                                       const std::vector<std::string>& arguments,
                                       std::chrono::milliseconds timeout);

}  // namespace rexglue::cli
