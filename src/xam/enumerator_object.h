/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @file        xam/enumerator_object.h
 * @brief       Enumerator object and its guest layouts
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#pragma once

#include <algorithm>
#include <cstring>
#include <vector>

#include <rex/platform.h>
#include <rex/types.h>
#include <rex/kernel/object/xam_object.h>
#include <rex/kernel/types/status.h>
#include <rex/utility.h>

namespace rex::xam {

struct X_KENUMERATOR {
  be_u32 app_id;
  be_u32 open_message;
  be_u32 close_message;
  be_u32 user_index;
  be_u32 items_per_enumerate;
  be_u32 flags;
};
REX_STATIC_ASSERT_SIZE(X_KENUMERATOR, 0x18);

struct X_KENUMERATOR_CONTENT_AGGREGATE {
  be_u32 magic;
  be_u32 handle;
};

using EnumeratorWriter =
    rex::MoveOnlyFunction<u32(u32 buffer_ptr, u8* buffer_data, u32* written_count)>;

struct EnumeratorObject final : kernel::IXAMObject {
  static constexpr u32 kTag = 0x454E554D;

  REX_XAM_API EnumeratorObject(size_t items_per_enumerate_in, size_t item_size_in,
                               EnumeratorWriter write_items_in);

  [[nodiscard]] u32 GetTag() const override { return kTag; }

  size_t items_per_enumerate;
  size_t item_size;
  EnumeratorWriter write_items;
  bool results_in_buffer = false;
};

class REX_XAM_API StaticItemList {
 public:
  StaticItemList(size_t items_per_enumerate, size_t item_size);

  u8* Append();

  template <typename T>
  T* Append() {
    return reinterpret_cast<T*>(Append());
  }

  [[nodiscard]] size_t GetItemCount() const { return item_count_; }

  u32 Write(u8* buffer_data, u32* written_count);

 private:
  size_t items_per_enumerate_;
  size_t item_size_;
  size_t item_count_ = 0;
  size_t current_item_ = 0;
  std::vector<u8> buffer_;
};

struct EnumeratorInit {
  u32 user_index;
  u32 app_id;
  u32 open_message;
  u32 close_message;
  u32 flags;
};

REX_XAM_API kernel::X_STATUS CreateEnumerator(kernel::X_HANDLE* out_handle,
                                              const EnumeratorInit& init,
                                              EnumeratorObject&& enumerator, u32 extra_size = 0,
                                              void** extra_buffer = nullptr);

}  // namespace rex::xam
