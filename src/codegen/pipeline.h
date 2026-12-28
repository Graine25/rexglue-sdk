/**
 * @file        codegen/pipeline.h
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "codegen_context.h"
#include "progress_reporter.h"
#include <rex/result.h>
#include <rex/types.h>
#include <rex/utility.h>

namespace rex {
namespace kernel {
class TitleRuntime;
}  // namespace kernel
}  // namespace rex

namespace rex::codegen {

class ToolApp;
class ToolRuntime;

class CodegenPipeline : public rex::MoveOnly {
 public:
  ~CodegenPipeline();

  CodegenPipeline(CodegenPipeline&&) noexcept;
  CodegenPipeline& operator=(CodegenPipeline&&) noexcept;

  [[nodiscard]] static Result<CodegenPipeline> Create(const std::filesystem::path& config_path,
                                                      ToolApp& tools);

  [[nodiscard]] Result<void> Run(bool force = false);
  [[nodiscard]] Result<void> RunAnalyze();
  [[nodiscard]] Result<void> RunWrite(bool force = false);

  CodegenContext& GetContext() { return *ctx_; }
  const CodegenContext& GetContext() const { return *ctx_; }

 private:
  CodegenPipeline() = default;

  std::unique_ptr<ToolRuntime> runtime_;
  std::unique_ptr<CodegenContext> ctx_;
};

[[nodiscard]] Result<void> Analyze(CodegenContext& ctx, IProgressReporter* reporter = nullptr);

}  // namespace rex::codegen

namespace rex::codegen::detail {

[[nodiscard]] Result<void> RegisterFunctions(CodegenContext& ctx,
                                             IProgressReporter* reporter = nullptr);

[[nodiscard]] Result<void> ScanRegions(CodegenContext& ctx, IProgressReporter* reporter = nullptr);

[[nodiscard]] Result<void> DiscoverFunctions(CodegenContext& ctx,
                                             IProgressReporter* reporter = nullptr);

[[nodiscard]] Result<void> GapFill(CodegenContext& ctx, IProgressReporter* reporter = nullptr);

[[nodiscard]] Result<void> MergeFunctions(CodegenContext& ctx,
                                          IProgressReporter* reporter = nullptr);

[[nodiscard]] Result<void> ValidateGraph(CodegenContext& ctx);

void WarnNonVolatileLiveIns(CodegenContext& ctx);

}  // namespace rex::codegen::detail
