/**
 * @file        codegen/codegen_writer.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "codegen_context.h"

namespace rex::codegen {

bool IsGeneratedOutputName(std::string_view filename, std::string_view project_name);

bool FlushOutputs(const std::filesystem::path& output_path, std::string_view project_name,
                  const std::vector<std::pair<std::string, std::string>>& writes,
                  std::vector<std::string>& written, std::vector<std::string>& unchanged,
                  std::vector<std::string>& deleted, std::span<const std::string> kept = {});

class CodegenWriter {
 public:
  CodegenWriter(CodegenContext& ctx);

  bool Write(bool force, u32 threads = 0);

  const std::vector<std::string>& GetDeletedFiles() const { return deleted_files_; }

  const std::vector<std::string>& GetWrittenFiles() const { return written_files_; }

  const std::vector<std::string>& GetUnchangedFiles() const { return unchanged_files_; }

 private:
  CodegenContext& ctx_;

  std::string out_;
  std::vector<std::pair<std::string, std::string>> pending_writes_;
  std::vector<std::string> deleted_files_;
  std::vector<std::string> written_files_;
  std::vector<std::string> unchanged_files_;

  template <class... Args>
  void Print(std::format_string<Args...> fmt, Args&&... args) {
    std::vformat_to(std::back_inserter(out_), fmt.get(), std::make_format_args(args...));
  }

  template <class... Args>
  void Println(std::format_string<Args...> fmt, Args&&... args) {
    std::vformat_to(std::back_inserter(out_), fmt.get(), std::make_format_args(args...));
    out_ += '\n';
  }

  void QueueOutput(std::string_view name);
  bool FlushPendingWrites();

  FunctionGraph& GetGraph();
  const FunctionGraph& GetGraph() const;
  const BinaryView& GetBinary() const;
  RecompilerConfig& GetConfig();
  const RecompilerConfig& GetConfig() const;
  AnalysisState& GetAnalysisState();
  const AnalysisState& GetAnalysisState() const;
};

}  // namespace rex::codegen
