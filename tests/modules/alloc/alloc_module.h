/**
 * @file        tests/modules/alloc/alloc_module.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace rex::test {

struct alignas(64) OverAligned {
  char bytes[64];
};

struct AllocEntries {
  std::vector<int>* (*make_vector)(size_t count);
  void (*fill_string)(std::string& out, size_t size);
  void (*delete_int)(int* value);
  void (*delete_array)(int* values);
  OverAligned* (*make_over_aligned)();
  void (*delete_over_aligned)(OverAligned* value);
  int* (*make_array)(size_t count);
};

}  // namespace rex::test
