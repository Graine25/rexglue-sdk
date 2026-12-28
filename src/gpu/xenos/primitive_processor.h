/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <utility>

#include <rex/hash.h>
#include <rex/assert.h>
#include "xenos/shader/shader.h"
#include <rex/types.h>
#include <rex/utility.h>
#include <rex/xenos/register.h>
#include "gpu/xenos/shared_memory.h"
#include "gpu/xenos/xenos_settings.h"
#include <rex/xenos/format.h>
#include <rex/xenos/state.h>
#include <rex/math.h>
#include <rex/memory.h>
#include <rex/platform.h>

#include "gpu/xenos/index_conversion.h"
#include "gpu/xenos/xenos_export.h"

namespace rex::gpu {

class REX_GPU_XENOS_API PrimitiveProcessor : public rex::NonCopyable,
                                             public IPhysicalWriteListener {
 public:
  enum ProcessedIndexBufferType : u8 {
    kNone,
    kGuestDMA,
    kHostConverted,
    kHostBuiltinForAuto,
    kHostBuiltinForDMA,
  };

  struct ProcessingResult {
    xenos::PrimitiveType guest_primitive_type;
    xenos::PrimitiveType host_primitive_type;
    Shader::HostVertexShaderType host_vertex_shader_type;
    xenos::TessellationMode tessellation_mode;
    u32 guest_draw_vertex_count;
    u32 host_draw_vertex_count;
    u32 line_loop_closing_index;
    ProcessedIndexBufferType index_buffer_type;
    u32 guest_index_base;
    xenos::IndexFormat host_index_format;
    xenos::Endian host_shader_index_endian;
    bool host_primitive_reset_enabled;
    size_t host_index_buffer_handle;
    bool host_tessellation_factors_24bit;
    bool IsTessellated() const {
      return Shader::IsHostVertexShaderTypeDomain(host_vertex_shader_type);
    }
  };

  static constexpr u32 kTessellationFactor24BitShift = 8;

  static constexpr u32 TessellationFactorTo24Bit(u32 factor_bits) {
    u32 encoded = factor_bits >> kTessellationFactor24BitShift;
    if ((factor_bits & 0x7F800000u) == 0x7F800000u && (factor_bits & 0x007FFFFFu)) {
      encoded |= 0x00400000u >> kTessellationFactor24BitShift;
    }
    return encoded;
  }

  virtual ~PrimitiveProcessor();

  bool Process(ProcessingResult& result_out, std::span<const u32> immediate_indices = {});

  PhysicalRange OnPhysicalWrite(PhysicalRange range, bool exact_range) override;

 protected:
  static constexpr u32 kMinRequiredConvertedIndexBufferSize =
      sizeof(u32) * (UINT16_MAX - 2) * 3 + REXGPU_PRIMITIVE_PROCESSOR_SIMD_SIZE;

  PrimitiveProcessor(const xenos::RegisterFile& register_file, const XenosSettings& settings,
                     IPhysicalMemory& memory, IPhysicalWriteWatch& watch,
                     SharedMemory& shared_memory)
      : register_file_(register_file),
        settings_(settings),
        physical_memory_(memory),
        write_watch_(watch),
        shared_memory_(shared_memory) {}

  bool InitializeCommon(bool full_32bit_vertex_indices_supported, bool triangle_fans_supported,
                        bool line_loops_supported, bool quad_lists_supported,
                        bool point_sprites_supported_without_vs_expansion,
                        bool rectangle_lists_supported_without_vs_expansion,
                        bool line_tessellation_supported = false);
  virtual bool InitializeBuiltinIndexBuffer(size_t size_bytes,
                                            std::function<void(void*)> fill_callback) = 0;
  void ShutdownCommon();

  void ClearPerFrameCache();

  static constexpr size_t GetBuiltinIndexBufferOffsetBytes(size_t handle) { return handle; }

  static ptrdiff_t GetSIMDCoalignmentOffset(const void* host_index_ptr, u32 guest_index_base) {
    return static_cast<ptrdiff_t>((guest_index_base - reinterpret_cast<uintptr_t>(host_index_ptr)) &
                                  (REXGPU_PRIMITIVE_PROCESSOR_SIMD_SIZE - 1));
  }

  virtual void* RequestHostConvertedIndexBufferForCurrentFrame(xenos::IndexFormat format,
                                                               u32 index_count,
                                                               bool coalign_for_simd,
                                                               u32 coalignment_original_address,
                                                               size_t& driver_handle_out) = 0;

 private:
  struct PassthroughIndexTransform {
    u16 operator()(u16 index) const { return index; }
    u32 operator()(u32 index) const { return index; }
  };
  struct To24NonSwappingIndexTransform {
    u32 operator()(u32 index) const { return index & xenos::kVertexIndexMask; }
  };
  struct To24Swapping8In16IndexTransform {
    u32 operator()(u32 index) const {
      return xenos::GPUSwap(index, xenos::Endian::k8in16) & xenos::kVertexIndexMask;
    }
  };
  struct To24Swapping8In32IndexTransform {
    u32 operator()(u32 index) const {
      return xenos::GPUSwap(index, xenos::Endian::k8in32) & xenos::kVertexIndexMask;
    }
  };
  struct To24Swapping16In32IndexTransform {
    u32 operator()(u32 index) const {
      return xenos::GPUSwap(index, xenos::Endian::k16in32) & xenos::kVertexIndexMask;
    }
  };

  static constexpr u32 GetTwoTriangleStripIndexCount(u32 strip_count) {
    return 4 * strip_count + (std::max(strip_count, UINT32_C(1)) - 1);
  }

  enum class FanFirstVertex : u8 {
    kPrevious,
    kCurrent,
    kCenter,
  };
  static constexpr FanFirstVertex GetFanFirstVertex(xenos::PrimitiveType type,
                                                    bool provoking_vertex_last) {
    if (type == xenos::PrimitiveType::kPolygon) {
      return FanFirstVertex::kCenter;
    }
    return provoking_vertex_last ? FanFirstVertex::kCurrent : FanFirstVertex::kPrevious;
  }
  template <typename Index>
  static Index* WriteFanTriangle(Index* dest, Index center, Index previous, Index current,
                                 FanFirstVertex first_vertex) {
    switch (first_vertex) {
      case FanFirstVertex::kPrevious:
        *(dest++) = previous;
        *(dest++) = current;
        *(dest++) = center;
        break;
      case FanFirstVertex::kCurrent:
        *(dest++) = current;
        *(dest++) = center;
        *(dest++) = previous;
        break;
      case FanFirstVertex::kCenter:
        *(dest++) = center;
        *(dest++) = previous;
        *(dest++) = current;
        break;
    }
    return dest;
  }

  static constexpr u32 GetTriangleFanListIndexCount(u32 fan_index_count) {
    return fan_index_count > 2 ? (fan_index_count - 2) * 3 : 0;
  }
  template <typename Index, typename IndexTransform>
  static void TriangleFanToList(Index* dest, const Index* source, u32 source_index_count,
                                const IndexTransform& index_transform,
                                FanFirstVertex first_vertex) {
    if (source_index_count <= 2) {
      return;
    }
    Index index_first = index_transform(source[0]);
    Index index_previous = index_transform(source[1]);
    for (u32 i = 2; i < source_index_count; ++i) {
      Index index_current = index_transform(source[i]);
      dest = WriteFanTriangle(dest, index_first, index_previous, index_current, first_vertex);
      index_previous = index_current;
    }
  }

  static constexpr u32 GetTriangleStripListIndexCount(u32 strip_index_count) {
    return strip_index_count > 2 ? (strip_index_count - 2) * 3 : 0;
  }
  template <typename Index, typename IndexTransform>
  static void TriangleStripToList(Index* dest, const Index* source, u32 source_index_count,
                                  const IndexTransform& index_transform) {
    for (u32 i = 2; i < source_index_count; ++i) {
      Index index_first = index_transform(source[i - 2]);
      Index index_second = index_transform(source[i - 1]);
      if (i & 1) {
        std::swap(index_first, index_second);
      }
      *(dest++) = index_first;
      *(dest++) = index_second;
      *(dest++) = index_transform(source[i]);
    }
  }

  static constexpr u32 GetLineLoopStripIndexCount(u32 loop_index_count) {
    return loop_index_count > 1 ? loop_index_count + 1 : 0;
  }
  template <typename Index, typename IndexTransform>
  static void LineLoopToStrip(Index* dest, const Index* source, u32 source_index_count,
                              const IndexTransform& index_transform) {
    if (source_index_count <= 1) {
      return;
    }
    Index index_first = index_transform(source[0]);
    dest[0] = index_first;
    for (u32 i = 1; i < source_index_count; ++i) {
      dest[i] = index_transform(source[i]);
    }
    dest[source_index_count] = index_first;
  }
  static void LineLoopToStrip(u16* dest, const u16* source, u32 source_index_count,
                              const PassthroughIndexTransform& index_transform);
  static void LineLoopToStrip(u32* dest, const u32* source, u32 source_index_count,
                              const PassthroughIndexTransform& index_transform);

  static constexpr u32 GetLineStripListIndexCount(u32 strip_index_count) {
    return strip_index_count > 1 ? (strip_index_count - 1) * 2 : 0;
  }
  template <typename Index, typename IndexTransform>
  static void LineStripToList(Index* dest, const Index* source, u32 source_index_count,
                              const IndexTransform& index_transform) {
    if (source_index_count <= 1) {
      return;
    }
    Index index_previous = index_transform(source[0]);
    for (u32 i = 1; i < source_index_count; ++i) {
      Index index_current = index_transform(source[i]);
      *(dest++) = index_previous;
      *(dest++) = index_current;
      index_previous = index_current;
    }
  }

  template <typename Index>
  static Index* WriteQuadListTriangles(Index* dest, Index index_0, Index index_1, Index index_2,
                                       Index index_3, bool provoking_vertex_last) {
    *(dest++) = provoking_vertex_last ? index_3 : index_0;
    *(dest++) = provoking_vertex_last ? index_0 : index_1;
    *(dest++) = provoking_vertex_last ? index_1 : index_2;
    *(dest++) = provoking_vertex_last ? index_3 : index_0;
    *(dest++) = provoking_vertex_last ? index_1 : index_2;
    *(dest++) = provoking_vertex_last ? index_2 : index_3;
    return dest;
  }
  static constexpr u32 GetQuadListTriangleListIndexCount(u32 quad_list_index_count) {
    return (quad_list_index_count / 4) * 6;
  }
  template <typename Index, typename IndexTransform>
  static void QuadListToTriangleList(Index* dest, const Index* source, u32 source_index_count,
                                     const IndexTransform& index_transform,
                                     bool provoking_vertex_last) {
    u32 quad_count = source_index_count / 4;
    for (u32 i = 0; i < quad_count; ++i) {
      dest = WriteQuadListTriangles(dest, index_transform(source[size_t{4} * i]),
                                    index_transform(source[4 * i + 1]),
                                    index_transform(source[4 * i + 2]),
                                    index_transform(source[4 * i + 3]), provoking_vertex_last);
    }
  }

  template <typename Index>
  static Index* WriteQuadStripTriangles(Index* dest, Index index_0, Index index_1, Index index_2,
                                        Index index_3, bool provoking_vertex_last) {
    if (provoking_vertex_last) {
      *(dest++) = index_3;
      *(dest++) = index_0;
      *(dest++) = index_1;
      *(dest++) = index_3;
      *(dest++) = index_2;
      *(dest++) = index_0;
      return dest;
    }
    *(dest++) = index_0;
    *(dest++) = index_1;
    *(dest++) = index_3;
    *(dest++) = index_0;
    *(dest++) = index_3;
    *(dest++) = index_2;
    return dest;
  }

  static constexpr u32 GetQuadStripTriangleListIndexCount(u32 quad_strip_index_count) {
    return quad_strip_index_count >= 4 ? (quad_strip_index_count - 2) / 2 * 6 : 0;
  }
  template <typename Index, typename IndexTransform>
  static void QuadStripToTriangleList(Index* dest, const Index* source, u32 source_index_count,
                                      const IndexTransform& index_transform,
                                      bool provoking_vertex_last) {
    if (source_index_count < 4) {
      return;
    }
    u32 quad_count = (source_index_count - 2) / 2;
    Index index_0 = index_transform(source[0]);
    Index index_1 = index_transform(source[1]);
    for (u32 i = 0; i < quad_count; ++i) {
      Index index_2 = index_transform(source[2 * i + 2]);
      Index index_3 = index_transform(source[2 * i + 3]);
      dest =
          WriteQuadStripTriangles(dest, index_0, index_1, index_2, index_3, provoking_vertex_last);
      index_0 = index_2;
      index_1 = index_3;
    }
  }

  static constexpr u32 GetQuadStripQuadListIndexCount(u32 quad_strip_index_count) {
    return quad_strip_index_count >= 4 ? (quad_strip_index_count - 2) / 2 * 4 : 0;
  }
  template <typename Index, typename IndexTransform>
  static void QuadStripToQuadList(Index* dest, const Index* source, u32 source_index_count,
                                  const IndexTransform& index_transform) {
    if (source_index_count < 4) {
      return;
    }
    u32 quad_count = (source_index_count - 2) / 2;
    Index index_0 = index_transform(source[0]);
    Index index_1 = index_transform(source[1]);
    for (u32 i = 0; i < quad_count; ++i) {
      Index index_2 = index_transform(source[2 * i + 2]);
      Index index_3 = index_transform(source[2 * i + 3]);
      *(dest++) = index_0;
      *(dest++) = index_1;
      *(dest++) = index_3;
      *(dest++) = index_2;
      index_0 = index_2;
      index_1 = index_3;
    }
  }

  struct SinglePrimitiveRange {
    SinglePrimitiveRange(u32 guest_offset, u32 guest_index_count, u32 host_index_count)
        : guest_offset(guest_offset),
          guest_index_count(guest_index_count),
          host_index_count(host_index_count) {}
    u32 guest_offset;
    u32 guest_index_count;
    u32 host_index_count;
  };
  template <std::invocable<u32> F>
  static u32 GetMultiPrimitiveHostIndexCountAndRanges(
      const F& single_primitive_guest_to_host_count, const u16* source, u32 source_index_count,
      u16 reset_index_guest_endian, std::deque<SinglePrimitiveRange>& ranges_append_out);
  template <std::invocable<u32> F>
  static u32 GetMultiPrimitiveHostIndexCountAndRanges(
      const F& single_primitive_guest_to_host_count, const u32* source, u32 source_index_count,
      u32 reset_index_guest_endian, u32 low_bits_mask_guest_endian,
      std::deque<SinglePrimitiveRange>& ranges_append_out);

  template <typename Index, typename IndexTransform, typename PrimitiveRangeIterator>
  static void ConvertSinglePrimitiveRanges(Index* dest, const Index* source,
                                           xenos::PrimitiveType source_primitive_type,
                                           xenos::PrimitiveType host_primitive_type,
                                           bool provoking_vertex_last,
                                           const IndexTransform& index_transform,
                                           const PrimitiveRangeIterator& ranges_beginning,
                                           const PrimitiveRangeIterator& ranges_end) {
    Index* dest_write_ptr = dest;
    switch (source_primitive_type) {
      case xenos::PrimitiveType::kTriangleFan:
      case xenos::PrimitiveType::kPolygon:
        for (PrimitiveRangeIterator range_it = ranges_beginning; range_it != ranges_end;
             ++range_it) {
          TriangleFanToList(dest_write_ptr, source + range_it->guest_offset,
                            range_it->guest_index_count, index_transform,
                            GetFanFirstVertex(source_primitive_type, provoking_vertex_last));
          dest_write_ptr += range_it->host_index_count;
        }
        break;
      case xenos::PrimitiveType::kTriangleStrip:
        for (PrimitiveRangeIterator range_it = ranges_beginning; range_it != ranges_end;
             ++range_it) {
          TriangleStripToList(dest_write_ptr, source + range_it->guest_offset,
                              range_it->guest_index_count, index_transform);
          dest_write_ptr += range_it->host_index_count;
        }
        break;
      case xenos::PrimitiveType::kLineLoop:
        for (PrimitiveRangeIterator range_it = ranges_beginning; range_it != ranges_end;
             ++range_it) {
          LineLoopToStrip(dest_write_ptr, source + range_it->guest_offset,
                          range_it->guest_index_count, index_transform);
          dest_write_ptr += range_it->host_index_count;
        }
        break;
      case xenos::PrimitiveType::kLineStrip:
        for (PrimitiveRangeIterator range_it = ranges_beginning; range_it != ranges_end;
             ++range_it) {
          LineStripToList(dest_write_ptr, source + range_it->guest_offset,
                          range_it->guest_index_count, index_transform);
          dest_write_ptr += range_it->host_index_count;
        }
        break;
      case xenos::PrimitiveType::kQuadList:
        for (PrimitiveRangeIterator range_it = ranges_beginning; range_it != ranges_end;
             ++range_it) {
          QuadListToTriangleList(dest_write_ptr, source + range_it->guest_offset,
                                 range_it->guest_index_count, index_transform,
                                 provoking_vertex_last);
          dest_write_ptr += range_it->host_index_count;
        }
        break;
      case xenos::PrimitiveType::kQuadStrip:
        for (PrimitiveRangeIterator range_it = ranges_beginning; range_it != ranges_end;
             ++range_it) {
          if (host_primitive_type == xenos::PrimitiveType::kQuadList) {
            QuadStripToQuadList(dest_write_ptr, source + range_it->guest_offset,
                                range_it->guest_index_count, index_transform);
          } else {
            QuadStripToTriangleList(dest_write_ptr, source + range_it->guest_offset,
                                    range_it->guest_index_count, index_transform,
                                    provoking_vertex_last);
          }
          dest_write_ptr += range_it->host_index_count;
        }
        break;
      default:
        REX_UNHANDLED_CASE(source_primitive_type);
    }
  }

  const xenos::RegisterFile& register_file_;
  const XenosSettings& settings_;
  IPhysicalMemory& physical_memory_;
  IPhysicalWriteWatch& write_watch_;
  SharedMemory& shared_memory_;

  bool full_32bit_vertex_indices_used_ = false;
  bool convert_triangle_fans_to_lists_ = false;
  bool convert_line_loops_to_strips_ = false;
  bool convert_quad_lists_to_triangle_lists_ = false;
  bool expand_point_sprites_in_vs_ = false;
  bool expand_rectangle_lists_in_vs_ = false;
  bool line_tessellation_used_ = false;

  size_t builtin_ib_offset_two_triangle_strips_ = SIZE_MAX;
  size_t builtin_ib_offset_triangle_fans_to_lists_ = SIZE_MAX;
  size_t builtin_ib_offset_quad_lists_to_triangle_lists_ = SIZE_MAX;

  std::deque<SinglePrimitiveRange> single_primitive_ranges_;

  static constexpr u32 kCacheBucketSizeBytesLog2 = 18;
  static constexpr u32 kCacheBucketSizeBytes = static_cast<u32>(1) << kCacheBucketSizeBytesLog2;
  static constexpr u32 kCacheBucketCount =
      rex::RoundUpPow2(SharedMemory::kBufferSize, kCacheBucketSizeBytes) / kCacheBucketSizeBytes;

  union CacheKey {
    u64 key;
    struct {
      u32 base;
      u32 count : 16;
      xenos::IndexFormat format : 1;
      xenos::Endian endian : 2;
      u32 is_reset_enabled : 1;
      xenos::PrimitiveType conversion_guest_primitive_type : 6;
      u32 non_vertex_32bit_dma_to_24bit : 1;
      u32 tessellation_factors_24bit : 1;
      u32 conversion_to_quad_list : 1;
      u32 is_provoking_vertex_last : 1;
    };

    CacheKey() : key(0) { REX_STATIC_ASSERT_SIZE(*this, sizeof(key)); }
    CacheKey(u32 base, u32 count, xenos::IndexFormat format, xenos::Endian endian,
             bool is_reset_enabled,
             xenos::PrimitiveType conversion_guest_primitive_type = xenos::PrimitiveType::kNone,
             bool non_vertex_32bit_dma_to_24bit = false, bool tessellation_factors_24bit = false,
             bool conversion_to_quad_list = false, bool is_provoking_vertex_last = false) {
      key = 0;
      this->base = base;
      this->count = count;
      this->format = format;
      this->endian = endian;
      this->is_reset_enabled = is_reset_enabled;
      this->conversion_guest_primitive_type = conversion_guest_primitive_type;
      this->non_vertex_32bit_dma_to_24bit = non_vertex_32bit_dma_to_24bit;
      this->tessellation_factors_24bit = tessellation_factors_24bit;
      this->conversion_to_quad_list = conversion_to_quad_list;
      this->is_provoking_vertex_last = is_provoking_vertex_last;
    }

    using Hasher = rex::KeyHasher<CacheKey>;
    bool operator==(const CacheKey& other_key) const { return key == other_key.key; }

    u32 GetSizeBytes() const {
      return count * (format == xenos::IndexFormat::kInt16 ? sizeof(u16) : sizeof(u32));
    }
  };

  struct CachedResult {
    u32 host_draw_vertex_count;
    ProcessedIndexBufferType index_buffer_type;
    xenos::IndexFormat host_index_format;
    xenos::Endian host_shader_index_endian;
    bool host_primitive_reset_enabled;
    size_t host_index_buffer_handle;
  };

  struct CacheEntry {
    static_assert(UINT16_MAX * sizeof(u32) <= (static_cast<size_t>(1) << kCacheBucketSizeBytesLog2),
                  "Assuming that primitive processor cache entries need to store to the "
                  "previous and to the next entries only within up to 2 buckets, so the "
                  "size of the cache buckets must be not smaller than the maximum guest "
                  "index buffer size");
    union {
      size_t free_next;
      size_t buckets_prev[2];
    };
    size_t buckets_next[2];
    CacheKey key;
    CachedResult result;
    static u32 GetBucketCount(CacheKey key) {
      u32 count = ((key.base + (key.GetSizeBytes() - 1)) >> kCacheBucketSizeBytesLog2) -
                  (key.base >> kCacheBucketSizeBytesLog2) + 1;
      REX_ASSERT(count <= 2, "Cache entries only store list links within 2 buckets");
      return count;
    }
    u32 GetBucketCount() const { return GetBucketCount(key); }
  };

  class CacheTransaction final {
   public:
    CacheTransaction(PrimitiveProcessor& processor, CacheKey key);
    const CachedResult* GetFoundResult() const {
      return result_type_ == ResultType::kExisting ? &result_ : nullptr;
    }
    void SetNewResult(const CachedResult& new_result) {
      REX_ASSERT(result_type_ != ResultType::kExisting);
      result_ = new_result;
      result_type_ = ResultType::kNewSet;
    }
    void Commit();
    ~CacheTransaction();

   private:
    PrimitiveProcessor& processor_;
    CacheKey key_;
    CachedResult result_;
    enum class ResultType : u8 {
      kNewUnset,
      kNewSet,
      kExisting,
    };
    ResultType result_type_ = ResultType::kNewUnset;
    bool committed_ = false;
  };

  std::deque<CacheEntry> cache_entry_pool_;

  ScopeGuard write_listener_;
  bool write_listener_registered_ = false;

  std::mutex cache_mutex_;
  std::unordered_map<CacheKey, size_t, CacheKey::Hasher> cache_map_;
  u32 cache_pending_base_ = 0;
  u32 cache_pending_size_bytes_ = 0;
  size_t cache_bucket_free_first_entry_ = SIZE_MAX;
  u64 cache_buckets_non_empty_l1_[(kCacheBucketCount + 63) / 64] = {};
  u64 cache_buckets_non_empty_l2_[(kCacheBucketCount + (64 * 64 - 1)) / (64 * 64)] = {};
  void UpdateCacheBucketsNonEmptyL2(
      u32 bucket_index_div_64, [[maybe_unused]] const std::lock_guard<std::mutex>& cache_lock) {
    u64& cache_buckets_non_empty_l2_ref = cache_buckets_non_empty_l2_[bucket_index_div_64 >> 6];
    u64 cache_buckets_non_empty_l2_bit = static_cast<u64>(1) << (bucket_index_div_64 & 63);
    if (cache_buckets_non_empty_l1_[bucket_index_div_64]) {
      cache_buckets_non_empty_l2_ref |= cache_buckets_non_empty_l2_bit;
    } else {
      cache_buckets_non_empty_l2_ref &= ~cache_buckets_non_empty_l2_bit;
    }
  }
  size_t cache_bucket_first_entries_[kCacheBucketCount];
};

}  // namespace rex::gpu
