/**
 * @file        tests/unit/kernel/kernel_fixture.h
 * @brief       A real tool mode TitleRuntime and guest threads for kernel export tests
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <rex/kernel/export.h>
#include <rex/ppc/context.h>
#include <rex/types.h>

namespace rex {
class IModule;
namespace apu {
class IAudioSystem;
}  // namespace apu
namespace kernel {
class TitleRuntime;
}  // namespace kernel
namespace ui {
class IUIControl;
class IUISystem;
}  // namespace ui
}  // namespace rex

namespace rex::test {

class Caller {
 public:
  Caller(PPCContext& ctx, u8* base, rex::kernel::TitleRuntime& runtime)
      : ctx_(ctx), base_(base), runtime_(runtime) {}

  u32 Kernel(std::string_view name, std::initializer_list<u64> args = {});

  class ResolvedExport {
   public:
    u32 operator()(Caller& caller, std::initializer_list<u64> args = {}) const {
      return caller.Run(fn_, args);
    }

   private:
    friend class Caller;
    explicit ResolvedExport(::PPCFunc* fn) : fn_(fn) {}

    ::PPCFunc* fn_;
  };

  static ResolvedExport Resolve(std::string_view name);

  static ResolvedExport Resolve(::PPCFunc* fn);

  u32 XAM(std::string_view name, std::initializer_list<u64> args = {});

  u32 Alloc(u32 size);

  u32 Load32(u32 address) const;

  u32 LoadAcquire32(u32 address) const;

  u8 Load8(u32 address) const;

  void Store32(u32 address, u32 value);

  u32 AllocString(std::string_view text);

  void Store64(u32 address, u64 value);

  u32 AllocQuad(i64 value);

  u32 AllocAttributes(std::string_view name, u32 attributes = 0);

  u32 Spawn(std::function<void(Caller&)> body, u32 creation_flags = 0);

  static u32 RegisterBody(std::function<void(Caller&)> body);

  inline static u32 start_thunk = 0;

  PPCContext& GetContext() const { return ctx_; }
  u8* GetBase() const { return base_; }
  rex::kernel::TitleRuntime& GetRuntime() const { return runtime_; }

 private:
  u32 Call(kernel::ExportModule module, std::string_view name, std::initializer_list<u64> args);
  u32 Run(::PPCFunc* fn, std::initializer_list<u64> args);

  PPCContext& ctx_;
  u8* base_;
  rex::kernel::TitleRuntime& runtime_;
};

class KernelFixture {
 public:
  explicit KernelFixture(const std::function<void(const std::filesystem::path&)>& populate = {},
                         std::vector<IModule*> providers = {}, std::string audio_driver = {},
                         std::string ui_driver = {});
  ~KernelFixture();

  rex::kernel::TitleRuntime& GetRuntime();

  rex::apu::IAudioSystem& GetAudio();

  rex::ui::IUISystem& GetUI();
  ui::IUIControl* GetUIControl();

  bool Pump();

  const std::filesystem::path& GetRoot() const;

  void RunOnGuestThread(const std::function<void(Caller&)>& body,
                        std::chrono::seconds timeout = std::chrono::seconds(20));

  void RunBenchmarkOnGuestThread(const std::function<void(Caller&)>& body);

  void RunUntilGuestThreadEnds(const std::function<void(Caller&)>& body);

 private:
  struct Impl;

  std::unique_ptr<Impl> impl_;
};

u32 CopyToGuest(Caller& c, std::span<const u8> bytes);

u32 PutFilled(Caller& c, u32 size);

std::vector<u8> ReadBytes(Caller& c, u32 address, u32 size);

std::vector<u8> ParseHex(std::string_view text);

std::string ToHex(std::span<const u8> bytes);

void Join(Caller& c, u32 handle);

u64 SystemTime(Caller& c);

}  // namespace rex::test
