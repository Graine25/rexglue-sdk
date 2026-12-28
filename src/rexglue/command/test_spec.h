/**
 * @file        rexglue/command/test_spec.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <istream>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/result.h>
#include <rex/types.h>

namespace rexglue::cli {

struct RegValue {
  std::string reg;
  std::string value;
  bool is_vector = false;
  bool is_float = false;
  std::string vec_values[4];
};

struct MemValue {
  std::string address;
  std::vector<u8> data;
};

struct TestSpec {
  std::string name;
  std::string symbol;
  std::vector<RegValue> inputs;
  std::vector<RegValue> outputs;
  std::vector<MemValue> mem_inputs;
  std::vector<MemValue> mem_outputs;
};

std::string BuildHierarchicalName(const std::string& stem, const std::string& label);

rex::Result<std::vector<TestSpec>> ParseTestSpecs(
    std::istream& in, const std::unordered_map<std::string, std::string>& symbols);

}  // namespace rexglue::cli
