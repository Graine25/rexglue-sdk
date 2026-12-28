/**
 * @file        gpu/xenos/host/deferred_stream.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include <rex/types.h>

namespace rex::gpu {

template <typename CommandType>
class DeferredStream {
 public:
  struct Header {
    CommandType command;
    u32 arguments_size_elements;
  };

  static constexpr size_t kHeaderSizeElements =
      (sizeof(Header) + sizeof(uintmax_t) - 1) / sizeof(uintmax_t);

  void Reserve(size_t bytes) { stream_.reserve(bytes / sizeof(uintmax_t)); }

  void Clear() { stream_.clear(); }

  const uintmax_t* Data() const { return stream_.data(); }

  size_t Size() const { return stream_.size(); }

  void* Write(CommandType command, size_t arguments_size_bytes) {
    size_t arguments_size_elements =
        (arguments_size_bytes + sizeof(uintmax_t) - 1) / sizeof(uintmax_t);
    size_t offset = stream_.size();
    stream_.resize(offset + kHeaderSizeElements + arguments_size_elements);
    Header& header = *reinterpret_cast<Header*>(stream_.data() + offset);
    header.command = command;
    header.arguments_size_elements = static_cast<u32>(arguments_size_elements);
    return stream_.data() + (offset + kHeaderSizeElements);
  }

 private:
  std::vector<uintmax_t> stream_;
};

}  // namespace rex::gpu
