/**
 * @file        xam/xam_title.h
 * @brief       The kernel interfaces of one title as XAM reads them (private)
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <rex/kernel/module.h>
#include <rex/kernel/object/notification_broadcaster.h>
#include <rex/kernel/object/object_table.h>
#include <rex/kernel/thread_registry.h>
#include <rex/xam/title_lifecycle.h>

namespace rex::xam {

struct XAMTitle : XAMKernelInterfaces {
  explicit XAMTitle(const XAMKernelInterfaces& title);

  kernel::IObjectTable& objects;
  kernel::IThreadRegistry& threads;
  kernel::IModuleRegistry& modules;
  kernel::INotificationBroadcaster& notifier;
  kernel::IOverlappedDispatcher& overlapped_dispatcher;
};

}  // namespace rex::xam
