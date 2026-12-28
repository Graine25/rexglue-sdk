/**
 * @file        xam/app/xam_apps.h
 * @brief       The XAM, XGI, XLiveBase and XMP apps that serve guest app messages
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 *
 * @remarks     Derived from Xenia's xenia/kernel/xam/apps/xam_app.h, xgi_app.h,
 *              xlivebase_app.h and xmp_app.h (Ben Vanik, 2015 to 2020).
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/platform.h>
#include <rex/types.h>
#include <rex/xam/achievement_manager.h>
#include <rex/xam/content_manager.h>
#include <rex/xam/app_manager.h>
#include <rex/platform/lock_order.h>

namespace rex {
namespace xam {

namespace apps {

class XAMApp : public rex::xam::XAMApplet {
 public:
  XAMApp(const XAMKernelInterfaces& title, rex::xam::IContentManager& content);

  kernel::X_HRESULT DispatchMessageSync(u32 message, u32 buffer_ptr, u32 buffer_length) override;

 private:
  rex::xam::IContentManager& content_;
};

class XGIApp : public rex::xam::XAMApplet {
 public:
  XGIApp(const XAMKernelInterfaces& title, rex::xam::IAchievementManager& achievements);

  kernel::X_HRESULT DispatchMessageSync(u32 message, u32 buffer_ptr, u32 buffer_length) override;

 private:
  rex::xam::IAchievementManager& achievements_;
};

class XLiveBaseApp : public rex::xam::XAMApplet {
 public:
  explicit XLiveBaseApp(const XAMKernelInterfaces& title);

  kernel::X_HRESULT DispatchMessageSync(u32 message, u32 buffer_ptr, u32 buffer_length) override;
};

class XMPApp : public rex::xam::XAMApplet {
 public:
  enum class State : u8 {
    kIdle = 0,
    kPlaying = 1,
    kPaused = 2,
  };
  // NOLINTNEXTLINE(performance-enum-size): holds the title u32 unchanged
  enum class PlaybackClient : u32 {
    kSystem = 0,
    kTitle = 1,
  };
  // NOLINTNEXTLINE(performance-enum-size): the title reads this u32 back
  enum class PlaybackMode : u32 {
    kUnknown = 0,
  };
  // NOLINTNEXTLINE(performance-enum-size): the title reads this u32 back
  enum class RepeatMode : u32 {
    kUnknown = 0,
  };
  struct Song {
    // NOLINTNEXTLINE(performance-enum-size): the title reads this u32 back
    enum class Format : u32 {
      kWma = 0,
      kMp3 = 1,
    };

    u32 handle;
    std::u16string file_path;
    std::u16string name;
    std::u16string artist;
    std::u16string album;
    std::u16string album_artist;
    std::u16string genre;
    u32 track_number;
    u32 duration_ms;
    Format format;
  };
  struct Playlist {
    u32 handle;
    std::u16string name;
    u32 flags;
    std::vector<std::unique_ptr<Song>> songs;
  };

  explicit XMPApp(const XAMKernelInterfaces& title);

  kernel::X_HRESULT XMPGetStatus(u32 state_ptr);

  kernel::X_HRESULT XMPCreateTitlePlaylist(u32 songs_ptr, u32 song_count, u32 playlist_name_ptr,
                                           const std::u16string& playlist_name, u32 flags,
                                           u32 out_song_handles, u32 out_playlist_handle);
  kernel::X_HRESULT XMPDeleteTitlePlaylist(u32 playlist_handle);
  kernel::X_HRESULT XMPPlayTitlePlaylist(u32 playlist_handle, u32 song_handle);
  kernel::X_HRESULT XMPContinue();
  kernel::X_HRESULT XMPStop(u32 reserved);
  kernel::X_HRESULT XMPPause();
  kernel::X_HRESULT XMPNext();
  kernel::X_HRESULT XMPPrevious();

  kernel::X_HRESULT DispatchMessageSync(u32 message, u32 buffer_ptr, u32 buffer_length) override;

 private:
  static const u32 kMsgStateChanged = 0x0A000001;
  static const u32 kMsgPlaybackBehaviorChanged = 0x0A000002;
  static const u32 kMsgPlaybackControllerChanged = 0x0A000003;

  void OnStateChanged();

  State state_;
  PlaybackClient playback_client_;
  PlaybackMode playback_mode_;
  RepeatMode repeat_mode_;
  u32 unknown_flags_;
  f32 volume_;
  Playlist* active_playlist_;
  size_t active_song_index_;

  rex::platform::RankedMutex mutex_{rex::platform::LockRank::kLeaf};
  std::unordered_map<u32, std::unique_ptr<Playlist>> playlists_;
  u32 next_playlist_handle_;
  u32 next_song_handle_;
};

}  // namespace apps

}  // namespace xam
}  // namespace rex
