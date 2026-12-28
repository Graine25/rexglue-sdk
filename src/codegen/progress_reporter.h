/**
 * @file        codegen/progress_reporter.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <rex/types.h>
#include <rex/utility.h>

namespace rex::codegen {

struct BinaryIdentity {
  std::string_view name;
  u32 title_id = 0;
  u32 media_id = 0;
  u32 version_major = 0;
  u32 version_minor = 0;
  u32 version_build = 0;
  u32 version_qfe = 0;
  u32 pe_time_date_stamp = 0;
};

class IProgressReporter : public NonCopyable {
 public:
  virtual ~IProgressReporter() = default;

  virtual void BinaryLoaded(const BinaryIdentity& info) = 0;

  virtual void ModuleStarted(std::string_view name, std::size_t index, std::size_t total) = 0;

  virtual void ModulePhaseStarted(std::string_view name) = 0;

  virtual void ModuleFinished(std::chrono::milliseconds elapsed) = 0;

  virtual void ProjectPhaseStarted(std::string_view name) = 0;

  virtual void ProjectPhaseFinished() = 0;
};

}  // namespace rex::codegen
