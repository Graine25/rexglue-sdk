/**
 * @file        kernel/title_state.h
 * @brief       What a TitleRuntime owns and the operations run on it
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 * @remarks     Based on Xenia emulator.h/cc
 */

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include <rex/ppc/image.h>
#include <rex/kernel/object/object.h>
#include <rex/kernel/types/thread.h>
#include <rex/hid/input_system.h>
#include <rex/module.h>
#include <rex/utility.h>
#include <rex/platform.h>
#include <rex/platform/lock_order.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/result.h>
#include <rex/filesystem/mount.h>
#include <rex/filesystem/file_system.h>
#include <rex/filesystem/xdbf.h>
#include <rex/kernel/guest_allocator.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/kernel_settings.h>
#include <rex/kernel/title_exit.h>
#include <rex/kernel/title_debug_output.h>
#include <rex/kernel/types/content.h>
#include <rex/title.h>
#include <rex/types.h>

#include "kernel/shim/heap.h"
#include "kernel/stfs_device_registry.h"

struct PPCFuncMapping;

namespace rex {

class ISettingsRegistryControl;

namespace apu {
class IAudioSystem;
}  // namespace apu
namespace gpu {
class IGraphicsControl;
}  // namespace gpu
namespace kernel {
class TitleContext;
}  // namespace kernel
namespace ui {
class IUIControl;
class IUISystem;
}  // namespace ui

namespace xam {
class IXAMTitleLifecycle;
class IXAMTitleServices;
class IAchievementManager;
class IContentManager;
}  // namespace xam

namespace filesystem {
class IFileSystem;
}  // namespace filesystem

namespace kernel {
class APU;
class Dispatcher;
class FunctionDispatcher;
class IDPCQueue;
class IOverlappedDispatcher;
class IModuleRegistry;
class INotificationBroadcaster;
class IObjectTable;
class IThreadRegistry;
class GuestAddressSpace;
class ModuleRegistry;
class NotificationBroadcaster;
class ObjectTable;
class ThreadRegistry;
class WorkspaceHeap;
}  // namespace kernel

namespace kernel {

class TitleState : public ITitleExit,
                   public ITitleDebugOutput,
                   public ITitleWorkspace,
                   public rex::NonCopyable {
 public:
  explicit TitleState(TitleRuntime& owner);

  ~TitleState();

  [[nodiscard]] Result<void> Load();

  [[nodiscard]] Result<void> Launch();

  void Unload(TitleUnloadReason reason);

  bool IsChanging() const { return launching_ || unloading_.load(); }

  IRecompiledImage* GetImage() const { return image_; }

  [[nodiscard]] Result<void> AddTitleEvents(ITitleEvents& events);

  void RemoveTitleEvents(ITitleEvents& events);

  bool IsLoaded() const;

  [[nodiscard]] Result<void> SetGameSource(std::shared_ptr<filesystem::IFileSystemProvider> source);

  [[nodiscard]] Result<void> SetVFSOverlays(std::vector<filesystem::MountSource> overlays);

  [[nodiscard]] Result<void> SetImageSelector(ImageSelector selector);

  bool IsRunning() const;

  u32 GetTitleID() const;
  std::unique_ptr<rex::filesystem::IXDBFTitleData> GetTitleXDBF() const;

  TitleInfo GetTitleInfo();

  kernel::GuestAddressSpace* GetAddressSpace() const { return memory_.get(); }

  GuestMemory& GetGuestMemory() const { return *guest_memory_; }

  filesystem::IFileSystem* GetFileSystem() const;

  STFSDeviceRegistry& GetSTFSDevices() { return stfs_devices_; }

  [[nodiscard]] static TitleRuntime* GetActive();

  [[nodiscard]] static IInterface* FindServedInterface(std::string_view name, u32 version);

  void InitializeGPURingBuffer(u32 address, u32 size_log2);

  void EnableGPUReadPointerWriteBack(u32 address, u32 block_size_log2);

  kernel::APU* GetAPU() const { return apu_.get(); }

  void SetAudioPaused(bool paused);

  bool IsAudioPaused() const;

  const VideoMode& GetVideoMode() const { return video_mode_; }

  kernel::FunctionDispatcher* GetFunctionDispatcher() const { return function_dispatcher_.get(); }

  std::optional<std::filesystem::path> FindMetadataPath(
      const std::filesystem::path& relative_path) const;

  rex::ui::IUISystem* GetUI() const { return ui_; }

  rex::kernel::XLanguage GetUserLanguage() const { return user_language_; }

  const ppc::PPCCodegenFlags& GetCodegenFlags() const { return codegen_flags_; }

  std::optional<ppc::PPCCallUsage> GetCallUsage(PPCFunc* host) const;

  void Shutdown();

  [[nodiscard]] Result<void> LoadXEXImage(const std::string_view module_path);

  X_HANDLE PrepareModuleLaunch();

  void ReportTitleLaunched();

  [[nodiscard]] bool IsTitleLaunched() const;

  [[nodiscard]] rex::ScopeGuard OnTitleExit(rex::MoveOnlyFunction<void(TitleExitReason)> callback);

  [[nodiscard]] rex::ScopeGuard OnTitleStopped(rex::MoveOnlyFunction<void()> callback);

  void ReportTitleExit(TitleExitReason reason);

  kernel::IObjectTable& GetObjectTable();

  kernel::IThreadRegistry& GetThreadRegistry();

  kernel::WorkspaceHeap& GetWorkspace();

  kernel::IModuleRegistry& GetModuleRegistry();

  kernel::INotificationBroadcaster& GetNotificationBroadcaster();

  rex::xam::IContentManager& GetContentManager();

  rex::xam::IAchievementManager& GetAchievementManager();

  kernel::IOverlappedDispatcher& GetOverlappedDispatcher();
  kernel::IDPCQueue& GetDPCQueue();

  u32 GetKernelGlobals() const { return kernel_guest_globals_; }

  u32 GetObjectTypeAddress(ObjectType type) const;

  u32 GetTitleProcess() const {
    return kernel_guest_globals_ + offsetof(kernel::KernelGuestGlobals, title_process);
  }

  u32 GetSystemProcess() const {
    return kernel_guest_globals_ + offsetof(kernel::KernelGuestGlobals, system_process);
  }

  u32 GetProcessInfoBlockAddress() const { return kernel_guest_globals_ ? GetTitleProcess() : 0; }

  void SetProcessType(u32 value);

  u32 GetProcessType() const;

  void TerminateTitle() override;

  void ExitTitle(TitleExitReason reason) override;

  void SetCategory(const rex::log::LogCategory& category) override;
  const rex::log::LogCategory& GetCategory() const override;
  bool IsEnabled() const override;
  TextEncoding GetEncoding() const override;
  void Write(std::string_view text, TextEncoding encoding) override;
  void Flush() override;

  [[nodiscard]] Result<u32> Allocate(u32 size, bool zero) override;
  void Free(u32 address) override;

  bool IsTerminatingTitle() const { return terminating_title_.load(std::memory_order_acquire); }

  void RegisterTitleTerminateNotification(u32 registration);

  void RemoveTitleTerminateNotification(u32 registration);

  KernelSettings& GetKernelSettings() const;

  kernel::shim::GuestHeap heap;
  std::atomic<u32> fiber_count{0};
  std::atomic<u32> audio_submit_logs{0};

  [[nodiscard]] Result<void> AttachSystems(gpu::IGraphicsControl* graphics, rex::ui::IUISystem* ui,
                                           ui::IUIControl* ui_control,
                                           rex::hid::IInputSystem* input,
                                           rex::apu::IAudioSystem* audio,
                                           const VideoMode& video_mode);

 private:
  TitleRuntime& owner_;

  [[nodiscard]] Result<void> LoadKernel();
  [[nodiscard]] Result<void> InstallImage();
  void DetachSystems();

  void ResolveRoots();
  [[nodiscard]] Result<void> CreateSubsystems();
  void DestroySubsystems();

  void StopGuestThreads(std::chrono::milliseconds timeout, bool include_dispatch = false);

  void StopThreads();
  static u32 GraphicsReadThunk(void* context, u32 address);
  static void GraphicsWriteThunk(void* context, u32 address, u32 value);
  void InitializeProcess(kernel::X_KPROCESS* process, u32 process_type, u8 unk_18, u8 unk_19,
                         u8 unk_1a);
  void SetProcessTLSVars(kernel::X_KPROCESS* process, u32 num_slots, u32 tls_data_size,
                         u32 tls_raw_data_address);
  void SetExecutableModule(X_HANDLE module);
  void CreateWorkspace(u32 size);
  [[nodiscard]] Result<void> CreateXAM();
  void BeginServing();
  void EndServing();
  void ReleaseXAMApps();
  void DestroyXAM();
  void LoadAchievements();

  bool RunTitleTerminateNotifications(std::chrono::milliseconds timeout);

  std::mutex title_exit_mutex_;
  rex::MoveOnlyFunction<void(TitleExitReason)> title_exit_callback_;
  u64 title_exit_serial_ = 0;
  bool title_exit_reported_ = false;
  std::mutex title_stopped_mutex_;
  rex::MoveOnlyFunction<void()> title_stopped_callback_;
  u64 title_stopped_serial_ = 0;
  bool load_finished_ = false;
  std::atomic<bool> title_launched_{false};
  TitleUnloadReason unload_reason_ = TitleUnloadReason::kAppStop;
  std::vector<ITitleEvents*> title_events_;
  bool title_events_open_ = false;
  std::atomic<bool> unloading_{false};
  bool launching_ = false;

  ImageSelector selector_;
  IRecompiledImage* image_ = nullptr;
  bool running_ = false;
  std::jthread monitor_;
  rex::ui::IUISystem* attached_ui_ = nullptr;
  std::filesystem::path game_data_root_;
  filesystem::MountFlags game_flags_ = filesystem::MountFlags::kNone;
  std::filesystem::path game_vfs_overlay_root_;
  std::filesystem::path game_vfs_write_overlay_root_;
  std::shared_ptr<filesystem::IFileSystemProvider> game_source_;
  std::vector<filesystem::MountSource> vfs_overlays_;
  std::filesystem::path user_data_root_;
  std::filesystem::path update_data_root_;
  std::filesystem::path metadata_root_;

  rex::ui::IUISystem* ui_ = nullptr;
  ui::IUIControl* ui_control_ = nullptr;
  rex::kernel::XLanguage user_language_ = rex::kernel::XLanguage::kEnglish;
  bool tool_mode_ = false;
  VideoMode video_mode_;
  ppc::PPCCodegenFlags codegen_flags_{};
  const PPCFuncMapping* func_mappings_ = nullptr;
  const ppc::PPCCallUsage* call_usage_ = nullptr;
  std::atomic<PPCFunc*>* slots_ = nullptr;
  PPCFunc* const* slot_callers_ = nullptr;
  u32 slot_count_ = 0;
  PPCFunc* unbound_call_ = nullptr;
  ppc::NamedAddress* const* addresses_ = nullptr;
  u32 address_count_ = 0;
  bool setup_complete_ = false;
  bool attached_ = false;

  std::unique_ptr<kernel::GuestAddressSpace> memory_;
  GuestMemory* guest_memory_ = nullptr;
  std::unique_ptr<kernel::FunctionDispatcher> function_dispatcher_;
  std::unique_ptr<filesystem::IFileSystem> file_system_;
  STFSDeviceRegistry stfs_devices_;
  ISettingsRegistryControl* settings_control_ = nullptr;
  std::unique_ptr<kernel::ObjectTable> object_table_;
  std::unique_ptr<kernel::ThreadRegistry> thread_registry_;
  std::unique_ptr<kernel::ModuleRegistry> module_registry_;
  std::unique_ptr<kernel::NotificationBroadcaster> notifier_;
  rex::xam::IXAMTitleLifecycle* xam_ = nullptr;
  std::atomic<const rex::log::LogCategory*> debug_category_{nullptr};
  rex::xam::IXAMTitleServices* xam_managers_ = nullptr;
  std::unique_ptr<TitleContext> title_context_;
  std::unique_ptr<kernel::Dispatcher> dispatcher_;
  std::unique_ptr<kernel::WorkspaceHeap> workspace_;
  u32 kernel_guest_globals_ = 0;
  std::atomic<bool> terminating_title_{false};
  std::atomic<bool> terminate_claimed_{false};
  rex::platform::RankedMutex terminate_mutex_{rex::platform::LockRank::kLeaf};
  std::vector<u32> terminate_registrations_;
  gpu::IGraphicsControl* graphics_ = nullptr;
  bool graphics_attached_ = false;
  std::unique_ptr<kernel::APU> apu_;
};

TitleState& StateOf(const TitleRuntime& runtime);

}  // namespace kernel
}  // namespace rex
