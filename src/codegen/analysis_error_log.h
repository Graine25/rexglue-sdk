/**
 * @file        codegen/analysis_error_log.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <rex/types.h>

namespace rex::codegen {

class AnalysisErrorLog {
 public:
  enum class Category : u8 {
    kUnresolvedCall,
    kMillicode,
  };

  struct Entry {
    Category category;
    u32 address;
    u32 secondary_address;
    std::string message;
  };

  void Add(Category cat, u32 addr, const std::string& msg);
  void Add(Category cat, u32 addr, u32 secondary, const std::string& msg);

  bool HasErrors() const { return !entries_.empty(); }
  size_t Count() const { return entries_.size(); }
  size_t Count(Category cat) const;

  const std::vector<Entry>& GetEntries() const { return entries_; }

  void PrintReport() const;
  void Clear() { entries_.clear(); }

  static const char* CategoryName(Category cat);

 private:
  std::vector<Entry> entries_;
};

}  // namespace rex::codegen
