/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <span>
#include <utility>
#include <vector>

#include <format>
#include <rex/assert.h>
#include <rex/types.h>
#include <rex/chrono.h>
#include <filesystem>
#include <rex/logging/log_category.h>
#include <rex/platform.h>
#include <rex/platform/thread.h>
#include <rex/hash.h>
#include "gpu/xenos/pipeline/shader/shader.h"
#include <rex/xenos/state.h>
#include <fstream>
#include <memory>
#include <rex/platform/sync.h>

#if REX_PLATFORM_WIN32
#include <io.h>
#else
#include <unistd.h>
#endif  // REX_PLATFORM_WIN32

namespace rex {
namespace gpu {

// Stdio storage files, which the shader and pipeline storage append to and truncate in place.
namespace storage_file {

inline FILE* Open(const std::filesystem::path& path, const char* mode) {
#if REX_PLATFORM_WIN32
  std::wstring wide_mode(mode, mode + std::strlen(mode));
  return _wfopen(path.c_str(), wide_mode.c_str());
#else
  return std::fopen(path.c_str(), mode);
#endif  // REX_PLATFORM_WIN32
}

inline bool Seek(FILE* file, i64 offset, int origin) {
#if REX_PLATFORM_WIN32
  return _fseeki64(file, offset, origin) == 0;
#else
  return fseeko(file, off_t(offset), origin) == 0;
#endif  // REX_PLATFORM_WIN32
}

inline i64 Tell(FILE* file) {
#if REX_PLATFORM_WIN32
  return _ftelli64(file);
#else
  return i64(ftello(file));
#endif  // REX_PLATFORM_WIN32
}

inline bool Truncate(FILE* file, u64 length) {
  std::fflush(file);
#if REX_PLATFORM_WIN32
  return _chsize_s(_fileno(file), i64(length)) == 0;
#else
  return ftruncate(fileno(file), off_t(length)) == 0;
#endif  // REX_PLATFORM_WIN32
}

}  // namespace storage_file

// Shader storage file format (.xsh) - shared between D3D12 and Vulkan backends.
// Stores guest shader microcode (Xbox 360 bytecode) for persistent caching.

// File magic: 'XESH'
constexpr u32 kShaderStorageMagic = 0x48534558;

// Header for each stored shader entry.
REX_PACKED_STRUCT(ShaderStoredHeader, {
  u64 ucode_data_hash;

  u32 ucode_dword_count : 31;
  xenos::ShaderType type : 1;

  // Increment when the format changes in an incompatible way.
  static constexpr u32 kVersion = 0x20201219;
});

// Pipeline storage file format (.xpso) - API-specific but with shared header.
// File magic: 'XEPS'
constexpr u32 kPipelineStorageMagic = 0x53504558;

// Storage directory structure:
//   <cache_root>/shaders/
//     shareable/           - Files shared between different machines/drivers
//       {TITLE_ID}.xsh     - Shader microcode (shared between D3D12/Vulkan)
//       {TITLE_ID}.*.xpso  - Pipeline descriptions (API-specific)
//     local/               - Files specific to this machine/driver
//       {TITLE_ID}.*.bin   - Driver-specific pipeline cache

inline std::filesystem::path GetShaderStorageRoot(const std::filesystem::path& cache_root) {
  return cache_root / "shaders";
}

inline std::filesystem::path GetShaderStorageShareableRoot(
    const std::filesystem::path& cache_root) {
  return GetShaderStorageRoot(cache_root) / "shareable";
}

inline std::filesystem::path GetShaderStorageLocalRoot(const std::filesystem::path& cache_root) {
  return GetShaderStorageRoot(cache_root) / "local";
}

inline std::filesystem::path GetShaderStorageFilePath(const std::filesystem::path& cache_root,
                                                      u32 title_id) {
  return GetShaderStorageShareableRoot(cache_root) / std::format("{:08X}.xsh", title_id);
}

// Ensures shader storage directories exist. Returns true on success.
inline bool EnsureShaderStorageDirectoriesExist(const std::filesystem::path& cache_root) {
  std::error_code error_code;
  auto shareable_root = GetShaderStorageShareableRoot(cache_root);
  if (!std::filesystem::exists(shareable_root)) {
    if (!std::filesystem::create_directories(shareable_root, error_code)) {
      REXGPU_ERROR(
          "Failed to create shader storage directory, persistent shader "
          "storage will be disabled: {}",
          shareable_root.string());
      return false;
    }
  }
  return true;
}

// File header for shader storage (.xsh).
REX_PACKED_STRUCT(ShaderStorageFileHeader, {
  u32 magic;
  u32 version_swapped;
});

// Validates the shader storage file header. Returns true if valid.
inline bool ValidateShaderStorageHeader(FILE* file, ShaderStorageFileHeader& header_out) {
  if (!fread(&header_out, sizeof(header_out), 1, file)) {
    return false;
  }
  return header_out.magic == rex::gpu::kShaderStorageMagic &&
         rex::byte_swap(header_out.version_swapped) == ShaderStoredHeader::kVersion;
}

// Writes a new shader storage file header.
inline bool WriteShaderStorageHeader(FILE* file) {
  ShaderStorageFileHeader header;
  header.magic = rex::gpu::kShaderStorageMagic;
  header.version_swapped = rex::byte_swap(ShaderStoredHeader::kVersion);
  return fwrite(&header, sizeof(header), 1, file) == 1;
}

// Reads shader entries from storage file and calls the callback for each.
// Returns the number of valid bytes read (for truncation on corruption).
// The callback signature is: bool(xenos::ShaderType type,
//                                  const uint32_t* ucode_dwords,
//                                  uint32_t ucode_dword_count,
//                                  uint64_t ucode_data_hash)
// Callback should return true to continue reading, false to stop.
template <typename Callback>
inline u64 ReadShaderEntries(FILE* file, Callback&& callback) {
  u64 valid_bytes = sizeof(ShaderStorageFileHeader);

  ShaderStoredHeader shader_header;
  std::vector<u32> ucode_dwords;
  ucode_dwords.reserve(0xFFFF);

  while (true) {
    if (!fread(&shader_header, sizeof(shader_header), 1, file)) {
      break;
    }
    size_t ucode_byte_count = shader_header.ucode_dword_count * sizeof(u32);
    ucode_dwords.resize(shader_header.ucode_dword_count);
    if (shader_header.ucode_dword_count && !fread(ucode_dwords.data(), ucode_byte_count, 1, file)) {
      break;
    }
    u64 ucode_data_hash = rex::HashXXH3(
        std::span<const u8>(reinterpret_cast<const u8*>(ucode_dwords.data()), ucode_byte_count));
    if (shader_header.ucode_data_hash != ucode_data_hash) {
      // Validation failed - corrupted entry.
      break;
    }
    valid_bytes += sizeof(shader_header) + ucode_byte_count;

    if (!callback(shader_header.type, ucode_dwords.data(), shader_header.ucode_dword_count,
                  ucode_data_hash)) {
      break;
    }
  }

  return valid_bytes;
}

// File header for pipeline storage (.xpso).
REX_PACKED_STRUCT(PipelineStorageFileHeader, {
  u32 magic;
  u32 magic_api;
  u32 version_swapped;
});

// Template class for shader and pipeline storage management.
// TPipelineStoredDescription is the API-specific pipeline description type.
template <typename TPipelineStoredDescription>
class ShaderStorageWriter {
 public:
  // Configuration for pipeline storage files.
  struct PipelineStorageConfig {
    std::string file_suffix;  // e.g., ".fsi.vk.xpso" or ".rov.d3d12.xpso"
    u32 api_magic;            // e.g., 'VKPS' or 'DXRO'
    u32 version;              // Pipeline description version
  };

  // Loads a shader read from storage into the backend's cache, returning it, or
  // nullptr if it can't be created.
  using ShaderLoadCallback =
      std::function<Shader*(rex::xenos::ShaderType type, const u32* ucode_dwords,
                            u32 ucode_dword_count, u64 ucode_data_hash)>;

  // Callback for translating shaders. Called with the set of
  // (ucode_hash, modification) pairs that need translation.
  // Implementation should handle parallel translation internally.
  using TranslateCallback =
      std::function<void(const std::set<std::pair<u64, u64>>& translations_needed)>;

  ShaderStorageWriter() = default;
  ~ShaderStorageWriter() { ShutdownShaderStorage(); }

  // Non-copyable.
  ShaderStorageWriter(const ShaderStorageWriter&) = delete;
  ShaderStorageWriter& operator=(const ShaderStorageWriter&) = delete;

  // Opens files, loads shaders, triggers translation, starts write thread.
  // Caller must call ShutdownShaderStorage() first if re-initializing.
  bool InitializeShaderStorage(const std::filesystem::path& cache_root, u32 title_id,
                               const PipelineStorageConfig& pipeline_config,
                               ShaderLoadCallback load_shader, TranslateCallback translate_shaders,
                               std::vector<TPipelineStoredDescription>& pipeline_descriptions_out) {
    cache_root_ = cache_root;
    title_id_ = title_id;

    if (!EnsureShaderStorageDirectoriesExist(cache_root)) {
      return false;
    }

    auto shader_storage_shareable_root = GetShaderStorageShareableRoot(cache_root);
    ++storage_index_;

    // Open pipeline storage file.
    auto pipeline_storage_file_path =
        shader_storage_shareable_root /
        std::format("{:08X}{}", title_id, pipeline_config.file_suffix);
    pipeline_storage_file_ = storage_file::Open(pipeline_storage_file_path, "a+b");
    if (!pipeline_storage_file_) {
      REXGPU_ERROR(
          "Failed to open the pipeline storage file for writing, persistent "
          "shader storage will be disabled: {}",
          pipeline_storage_file_path.string());
      return false;
    }
    // "a+" leaves the read position at end of file on the BSDs, macOS included.
    // Without this the header read finds nothing and the file looks corrupt.
    storage_file::Seek(pipeline_storage_file_, 0, SEEK_SET);

    // Read pipeline descriptions.
    const u32 pipeline_storage_version_swapped = rex::byte_swap(pipeline_config.version);
    PipelineStorageFileHeader pipeline_header;
    if (fread(&pipeline_header, sizeof(pipeline_header), 1, pipeline_storage_file_) &&
        pipeline_header.magic == kPipelineStorageMagic &&
        pipeline_header.magic_api == pipeline_config.api_magic &&
        pipeline_header.version_swapped == pipeline_storage_version_swapped) {
      // Valid header, read pipeline descriptions.
      storage_file::Seek(pipeline_storage_file_, 0, SEEK_END);
      i64 pipeline_storage_told_end = storage_file::Tell(pipeline_storage_file_);
      size_t pipeline_storage_told_count =
          size_t(pipeline_storage_told_end >= i64(sizeof(pipeline_header))
                     ? (u64(pipeline_storage_told_end) - sizeof(pipeline_header)) /
                           sizeof(TPipelineStoredDescription)
                     : 0);
      if (pipeline_storage_told_count) {
        storage_file::Seek(pipeline_storage_file_, i64(sizeof(pipeline_header)), SEEK_SET);
        pipeline_descriptions_out.resize(pipeline_storage_told_count);
        pipeline_descriptions_out.resize(
            fread(pipeline_descriptions_out.data(), sizeof(TPipelineStoredDescription),
                  pipeline_storage_told_count, pipeline_storage_file_));
        // Validate each description's hash.
        size_t valid_count = 0;
        for (size_t i = 0; i < pipeline_descriptions_out.size(); ++i) {
          const TPipelineStoredDescription& desc = pipeline_descriptions_out[i];
          if (rex::HashXXH3(std::span<const u8>(reinterpret_cast<const u8*>(&desc.description),
                                                sizeof(desc.description))) !=
              desc.description_hash) {
            break;
          }
          ++valid_count;
        }
        pipeline_descriptions_out.resize(valid_count);
      }
      // Truncate to last valid description.
      storage_file::Truncate(pipeline_storage_file_,
                             u64(sizeof(pipeline_header) + sizeof(TPipelineStoredDescription) *
                                                               pipeline_descriptions_out.size()));
    } else {
      // Write new header.
      storage_file::Truncate(pipeline_storage_file_, 0);
      pipeline_header.magic = kPipelineStorageMagic;
      pipeline_header.magic_api = pipeline_config.api_magic;
      pipeline_header.version_swapped = pipeline_storage_version_swapped;
      if (fwrite(&pipeline_header, sizeof(pipeline_header), 1, pipeline_storage_file_) != 1) {
        REXGPU_ERROR("Failed to write pipeline storage header");
        fclose(pipeline_storage_file_);
        pipeline_storage_file_ = nullptr;
        return false;
      }
    }

    // Open shader storage file.
    auto shader_storage_file_path = GetShaderStorageFilePath(cache_root, title_id);
    shader_storage_file_ = storage_file::Open(shader_storage_file_path, "a+b");
    if (!shader_storage_file_) {
      REXGPU_ERROR(
          "Failed to open the guest shader storage file for writing, "
          "persistent shader storage will be disabled: {}",
          shader_storage_file_path.string());
      fclose(pipeline_storage_file_);
      pipeline_storage_file_ = nullptr;
      return false;
    }
    storage_file::Seek(shader_storage_file_, 0, SEEK_SET);

    // Load shaders from storage. Each is marked as stored so a draw doesn't
    // write it again, which also skips one stored twice.
    std::vector<Shader*> shaders_loaded;
    ShaderStorageFileHeader shader_header;
    if (ValidateShaderStorageHeader(shader_storage_file_, shader_header)) {
      u64 shader_storage_valid_bytes = ReadShaderEntries(
          shader_storage_file_, [&](rex::xenos::ShaderType type, const u32* ucode_dwords,
                                    u32 ucode_dword_count, u64 ucode_data_hash) {
            rex::gpu::Shader* shader =
                load_shader(type, ucode_dwords, ucode_dword_count, ucode_data_hash);
            if (shader && shader->ucode_storage_index() != storage_index_) {
              shader->SetUcodeStorageIndex(storage_index_);
              shaders_loaded.push_back(shader);
            }
            return true;
          });
      storage_file::Truncate(shader_storage_file_, shader_storage_valid_bytes);
    } else {
      // Write new header.
      storage_file::Truncate(shader_storage_file_, 0);
      if (!WriteShaderStorageHeader(shader_storage_file_)) {
        REXGPU_ERROR("Failed to write shader storage header");
        fclose(shader_storage_file_);
        shader_storage_file_ = nullptr;
        fclose(pipeline_storage_file_);
        pipeline_storage_file_ = nullptr;
        return false;
      }
    }
    REXGPU_INFO("Loaded {} shaders from storage", shaders_loaded.size());

    // Collect shader translations needed from pipeline descriptions.
    std::set<std::pair<u64, u64>> translations_needed;
    for (const TPipelineStoredDescription& desc : pipeline_descriptions_out) {
      translations_needed.emplace(desc.description.vertex_shader_hash,
                                  desc.description.vertex_shader_modification);
      if (desc.description.pixel_shader_hash) {
        translations_needed.emplace(desc.description.pixel_shader_hash,
                                    desc.description.pixel_shader_modification);
      }
    }
    REXGPU_INFO("Loaded {} pipeline descriptions, {} shader translations needed",
                pipeline_descriptions_out.size(), translations_needed.size());

    AnalyzeStoredShaders(shaders_loaded, translations_needed);

    // Translate shaders (callback handles parallel translation).
    if (!translations_needed.empty() && translate_shaders) {
      translate_shaders(translations_needed);
    }

    // Start the write thread.
    storage_write_thread_shutdown_ = false;
    storage_write_thread_ = rex::platform::Thread::Create({}, [this]() { WriteThread(); });
    storage_write_thread_->SetName("Shader Storage Writer");

    return true;
  }

  // Shutdown storage: stops write thread, closes files.
  void ShutdownShaderStorage() {
    if (storage_write_thread_) {
      {
        std::lock_guard<std::mutex> lock(storage_write_request_lock_);
        storage_write_thread_shutdown_ = true;
      }
      storage_write_request_cond_.notify_one();
      rex::platform::Wait(storage_write_thread_.get(), false);
      storage_write_thread_.reset();
    }

    {
      std::lock_guard<std::mutex> lock(storage_write_request_lock_);
      storage_write_shader_queue_.clear();
      storage_write_pipeline_queue_.clear();
      storage_write_flush_shaders_ = false;
      storage_write_flush_pipelines_ = false;
    }

    if (pipeline_storage_file_) {
      fclose(pipeline_storage_file_);
      pipeline_storage_file_ = nullptr;
    }
    if (shader_storage_file_) {
      fclose(shader_storage_file_);
      shader_storage_file_ = nullptr;
    }

    cache_root_.clear();
    title_id_ = 0;
  }

  u32 storage_index() const { return storage_index_; }
  FILE* GetShaderStorageFile() const { return shader_storage_file_; }
  FILE* GetPipelineStorageFile() const { return pipeline_storage_file_; }
  bool IsActive() const { return shader_storage_file_ != nullptr; }
  const std::filesystem::path& GetCacheRoot() const { return cache_root_; }
  u32 title_id() const { return title_id_; }

  void QueueShaderWrite(const rex::gpu::Shader* shader) {
    if (!shader_storage_file_) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(storage_write_request_lock_);
      storage_write_shader_queue_.push_back(shader);
    }
    storage_write_request_cond_.notify_one();
  }

  void QueuePipelineWrite(const TPipelineStoredDescription& description) {
    if (!pipeline_storage_file_) {
      return;
    }
    {
      std::lock_guard<std::mutex> lock(storage_write_request_lock_);
      storage_write_pipeline_queue_.push_back(description);
    }
    storage_write_request_cond_.notify_one();
  }

  void RequestFlush(bool flush_shaders, bool flush_pipelines) {
    bool need_notify = false;
    {
      std::lock_guard<std::mutex> lock(storage_write_request_lock_);
      if (flush_shaders) {
        storage_write_flush_shaders_ = true;
        need_notify = true;
      }
      if (flush_pipelines) {
        storage_write_flush_pipelines_ = true;
        need_notify = true;
      }
    }
    if (need_notify) {
      storage_write_request_cond_.notify_one();
    }
  }

 private:
  // Analyzes the loaded shaders a stored pipeline uses, in parallel. Analysis
  // is per ucode, so the modification in the pair is ignored. A draw analyzes
  // any other shader when it first uses it.
  static void AnalyzeStoredShaders(const std::vector<Shader*>& shaders_loaded,
                                   const std::set<std::pair<u64, u64>>& translations_needed) {
    u64 analysis_start = rex::Clock::GetHostTickCount();
    std::vector<Shader*> shaders_to_analyze;
    for (Shader* shader : shaders_loaded) {
      u64 ucode_data_hash = shader->GetUcodeDataHash();
      if (!shader->IsUcodeAnalyzed() &&
          translations_needed.lower_bound(std::make_pair(ucode_data_hash, u64(0))) !=
              translations_needed.upper_bound(std::make_pair(ucode_data_hash, UINT64_MAX))) {
        shaders_to_analyze.push_back(shader);
      }
    }
    if (shaders_to_analyze.empty()) {
      return;
    }

    std::atomic<size_t> analysis_index{0};
    auto analyze_function = [&]() {
      string::StringBuffer ucode_disasm_buffer;
      while (true) {
        size_t index = analysis_index.fetch_add(1);
        if (index >= shaders_to_analyze.size()) {
          break;
        }
        shaders_to_analyze[index]->AnalyzeUcode(ucode_disasm_buffer, {});
      }
    };
    size_t logical_processor_count = std::thread::hardware_concurrency();
    if (!logical_processor_count) {
      logical_processor_count = 6;
    }
    size_t thread_count = std::min(logical_processor_count - size_t(1), shaders_to_analyze.size());
    std::vector<std::unique_ptr<rex::platform::Thread>> analysis_threads;
    for (size_t i = 0; i < thread_count; ++i) {
      auto thread = rex::platform::Thread::Create({}, analyze_function);
      if (thread) {
        thread->SetName("Shader Analysis");
        analysis_threads.push_back(std::move(thread));
      }
    }
    // The calling thread takes part too.
    analyze_function();
    for (auto& thread : analysis_threads) {
      rex::platform::Wait(thread.get(), false);
    }

    REXGPU_INFO("Analyzed {} shaders in {} ms", shaders_to_analyze.size(),
                (rex::Clock::GetHostTickCount() - analysis_start) * 1000 /
                    rex::Clock::GetHostTickFrequency());
  }

  void WriteThread() {
    ShaderStoredHeader shader_header;
    std::memset(&shader_header, 0, sizeof(shader_header));

    std::vector<u32> ucode_guest_endian;
    ucode_guest_endian.reserve(0xFFFF);

    bool flush_shaders = false;
    bool flush_pipelines = false;

    while (true) {
      if (flush_shaders) {
        flush_shaders = false;
        REX_ASSERT(shader_storage_file_);
        fflush(shader_storage_file_);
      }
      if (flush_pipelines) {
        flush_pipelines = false;
        REX_ASSERT(pipeline_storage_file_);
        fflush(pipeline_storage_file_);
      }

      const rex::gpu::Shader* shader = nullptr;
      TPipelineStoredDescription pipeline_description;
      bool write_pipeline = false;
      {
        std::unique_lock<std::mutex> lock(storage_write_request_lock_);
        if (storage_write_thread_shutdown_) {
          return;
        }
        if (!storage_write_shader_queue_.empty()) {
          shader = storage_write_shader_queue_.front();
          storage_write_shader_queue_.pop_front();
        } else if (storage_write_flush_shaders_) {
          storage_write_flush_shaders_ = false;
          flush_shaders = true;
        }
        if (!storage_write_pipeline_queue_.empty()) {
          std::memcpy(static_cast<void*>(&pipeline_description),
                      &storage_write_pipeline_queue_.front(), sizeof(pipeline_description));
          storage_write_pipeline_queue_.pop_front();
          write_pipeline = true;
        } else if (storage_write_flush_pipelines_) {
          storage_write_flush_pipelines_ = false;
          flush_pipelines = true;
        }
        if (!shader && !write_pipeline && !flush_shaders && !flush_pipelines) {
          storage_write_request_cond_.wait(lock);
          continue;
        }
      }

      if (shader) {
        shader_header.ucode_data_hash = shader->GetUcodeDataHash();
        shader_header.ucode_dword_count = shader->GetUcodeDwordCount();
        shader_header.type = shader->GetType();
        REX_ASSERT(shader_storage_file_);
        if (fwrite(&shader_header, sizeof(shader_header), 1, shader_storage_file_) != 1) {
          REXGPU_ERROR("Failed to write shader header to storage");
        } else if (shader_header.ucode_dword_count) {
          ucode_guest_endian.resize(shader_header.ucode_dword_count);
          // Need to swap because the hash is calculated for the shader with
          // guest endianness.
          rex::memory::copy_and_swap(ucode_guest_endian.data(), shader->ucode_dwords(),
                                     shader_header.ucode_dword_count);
          if (fwrite(ucode_guest_endian.data(), shader_header.ucode_dword_count * sizeof(u32), 1,
                     shader_storage_file_) != 1) {
            REXGPU_ERROR("Failed to write shader ucode to storage");
          }
        }
      }

      if (write_pipeline) {
        REX_ASSERT(pipeline_storage_file_);
        if (fwrite(&pipeline_description, sizeof(pipeline_description), 1,
                   pipeline_storage_file_) != 1) {
          REXGPU_ERROR("Failed to write pipeline description to storage");
        }
      }
    }
  }

  std::filesystem::path cache_root_;
  u32 title_id_ = 0;
  u32 storage_index_ = 0;

  FILE* shader_storage_file_ = nullptr;
  FILE* pipeline_storage_file_ = nullptr;

  std::unique_ptr<rex::platform::Thread> storage_write_thread_;
  std::mutex storage_write_request_lock_;
  std::condition_variable storage_write_request_cond_;
  std::deque<const rex::gpu::Shader*> storage_write_shader_queue_;
  std::deque<TPipelineStoredDescription> storage_write_pipeline_queue_;
  bool storage_write_flush_shaders_ = false;
  bool storage_write_flush_pipelines_ = false;
  bool storage_write_thread_shutdown_ = false;
};

// Hands each pipeline description loaded from storage to |queue_stored|, which
// either queues the pipeline's creation, setting its Shader*& argument to the
// vertex shader, and returns nullptr, or returns why it didn't. Logs the
// outcome and returns how many were queued.
template <typename TPipelineStoredDescription, typename QueueStored>
size_t ReplayStoredPipelines(const std::vector<TPipelineStoredDescription>& stored_descriptions,
                             QueueStored&& queue_stored) {
  if (stored_descriptions.empty()) {
    return 0;
  }
  u64 start_ticks = rex::Clock::GetHostTickCount();
  size_t queued_count = 0;
  std::vector<std::pair<std::string_view, size_t>> skip_counts;
  for (const TPipelineStoredDescription& stored_description : stored_descriptions) {
    rex::gpu::Shader* vertex_shader = nullptr;
    const char* skip_reason = queue_stored(stored_description, vertex_shader);
    if (skip_reason) {
      auto skip_it =
          std::find_if(skip_counts.begin(), skip_counts.end(),
                       [&](const auto& skip_count) { return skip_count.first == skip_reason; });
      if (skip_it != skip_counts.end()) {
        ++skip_it->second;
      } else {
        skip_counts.emplace_back(skip_reason, 1);
      }
      continue;
    }
    // Stored shaders count as drawn only with a pipeline queued for them here,
    // which those only another backend or render target path drew lack.
    vertex_shader->SetDrawn();
    ++queued_count;
  }
  std::string skipped;
  for (const auto& [skip_reason, count] : skip_counts) {
    skipped += std::format("{}{} {}", skipped.empty() ? " (" : ", ", count, skip_reason);
  }
  if (!skipped.empty()) {
    skipped += ')';
  }
  REXGPU_INFO(
      "Pipeline storage: {} of {} stored pipelines queued in {} ms{}", queued_count,
      stored_descriptions.size(),
      (rex::Clock::GetHostTickCount() - start_ticks) * 1000 / rex::Clock::GetHostTickFrequency(),
      skipped);
  return queued_count;
}

}  // namespace gpu
}  // namespace rex
