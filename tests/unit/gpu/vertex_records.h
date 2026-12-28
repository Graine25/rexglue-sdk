/**
 * @file        tests/unit/gpu/vertex_records.h
 * @brief       Reads the console fixtures of fixed point, packed and biased vertex fetches.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include "rex_test.h"

#include <array>
#include <compare>
#include <cstddef>
#include <span>
#include <vector>

#include <rex/types.h>
#include <rex/xenos/format.h>
#include <rex/xenos/texture.h>

#include "console_records.h"
#include "microcode_builder.h"
#include "shadergen/shader_binding_layout.h"

namespace rex::test {

struct VertexFetch {
  xenos::VertexFormat format = xenos::VertexFormat::k_32_32_32_32_FLOAT;
  bool is_signed = false;
  bool is_integer = false;
  xenos::Endian128 endian = xenos::Endian128::k8in32;
  u32 format_number = 0;
  i32 exp_adjust = 0;
  u32 signed_rf_mode = 0;
  u32 destination_swizzle = shader_test::FetchSwizzle(0, 1, 2, 3);

  auto operator<=>(const VertexFetch&) const = default;
};

struct FetchRecord {
  VertexFetch fetch;
  std::array<u32, 4> element = {};
  std::array<u32, 4> preload = {};
  u32 mask = 0b1111;
  std::array<u32, 4> expected = {};
};

inline VertexFetch MakeNamedFetch(u32 format_number, bool is_signed, bool is_integer) {
  VertexFetch fetch;
  fetch.format = xenos::GetVertexFormatReadAs(static_cast<xenos::VertexFormat>(format_number));
  fetch.is_signed = is_signed;
  fetch.is_integer = is_integer;
  fetch.format_number = format_number;
  return fetch;
}

inline u32 GetComponentDword(xenos::VertexFormat format, u32 component) {
  xenos::VertexInputBinding entry;
  entry.format = format;
  const u32 bits = xenos::GetVertexInputComponentBits(entry);
  return bits ? component * bits / 32 : 0;
}

inline FetchRecord MakeComponentRecord(const VertexFetch& fetch, u32 component, u32 dword,
                                       u32 expected) {
  FetchRecord record;
  record.fetch = fetch;
  record.element[GetComponentDword(fetch.format, component)] = dword;
  record.mask = 1u << component;
  record.expected[component] = expected;
  return record;
}

struct ComponentColumns {
  size_t format;
  size_t is_signed;
  size_t is_integer;
  size_t signed_rf_mode;
  size_t component;
  size_t dword;
  size_t value;
};

inline VertexFetch MakeRecordFetch(std::span<const u32> record, const ComponentColumns& columns) {
  REQUIRE(record[columns.is_signed] < 2);
  REQUIRE(record[columns.is_integer] < 2);
  REQUIRE(record[columns.signed_rf_mode] < 2);
  REQUIRE(record[columns.component] < 4);
  VertexFetch fetch = MakeNamedFetch(record[columns.format], record[columns.is_signed] != 0,
                                     record[columns.is_integer] != 0);
  fetch.signed_rf_mode = record[columns.signed_rf_mode];
  return fetch;
}

inline std::vector<FetchRecord> ReadFixedPointRecords(const char* file) {
  constexpr ComponentColumns kColumns = {0, 1, 2, 3, 4, 5, 6};
  const ConsoleRecords fixture = ReadConsoleRecords(file);
  REQUIRE(fixture.columns == "format,signed,integer,rf_mode,component,dword,value");
  std::vector<FetchRecord> records;
  records.reserve(fixture.count);
  for (size_t i = 0; i < fixture.count; ++i) {
    const std::span<const u32> record = fixture.GetRecord(i);
    records.push_back(
        MakeComponentRecord(MakeRecordFetch(record, kColumns), record[4], record[5], record[6]));
  }
  return records;
}

inline std::vector<FetchRecord> ReadPackedWRecords() {
  constexpr u32 kNoPreset = 0xFFFFFFFF;
  constexpr ComponentColumns kColumns = {0, 1, 2, 3, 4, 5, 7};
  const ConsoleRecords fixture = ReadConsoleRecords("V-PACKED-W.txt");
  REQUIRE(fixture.columns == "format,signed,integer,rf_mode,component,dword,preset,value");
  std::vector<FetchRecord> records;
  records.reserve(fixture.count);
  for (size_t i = 0; i < fixture.count; ++i) {
    const std::span<const u32> record = fixture.GetRecord(i);
    REQUIRE(record[4] == 3);
    FetchRecord& entry = records.emplace_back(
        MakeComponentRecord(MakeRecordFetch(record, kColumns), 3, record[5], record[7]));
    if (record[6] != kNoPreset) {
      entry.preload = {0x40E00000, 0x41000000, 0x41100000, record[6]};
    }
  }
  return records;
}

inline std::vector<FetchRecord> ReadExponentBiasRecords() {
  const ConsoleRecords fixture = ReadConsoleRecords("V-EXPBIAS.txt");
  REQUIRE(fixture.columns == "set,format,signed,integer,exp,component,dword,value");
  std::vector<FetchRecord> records;
  records.reserve(fixture.count);
  for (size_t i = 0; i < fixture.count; ++i) {
    const std::span<const u32> record = fixture.GetRecord(i);
    REQUIRE(record[0] < 3);
    VertexFetch fetch = MakeNamedFetch(record[1], record[2] != 0, record[3] != 0);
    fetch.exp_adjust = static_cast<i32>(record[4]);
    REQUIRE(fetch.exp_adjust >= -32);
    REQUIRE(fetch.exp_adjust <= 31);
    records.push_back(MakeComponentRecord(fetch, record[5], record[6], record[7]));
  }
  return records;
}

}  // namespace rex::test
