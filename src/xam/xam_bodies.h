/**
 * @file        xam/xam_bodies.h
 * @brief       The XAM export bodies the kernel forwards to (private)
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <span>
#include <string_view>

#include <rex/kernel/shim.h>
#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/xam/xam_exports.h>

namespace rex::xam {

class XAMExports final : public IXAMExports {
 public:
  [[nodiscard]] std::span<const XAMBody> GetBodies() const override;
};

class XAMBodyRegistrar {
 public:
  XAMBodyRegistrar(std::string_view name, PPCFunc* function) noexcept;

 private:
  friend class XAMExports;

  XAMBody body_;
  XAMBodyRegistrar* next_ = nullptr;
};

}  // namespace rex::xam

#ifdef REXGLUE_ENABLE_PROFILING
#include <tracy/Tracy.hpp>
#define REX_XAM_BODY_ZONE(name) ZoneNamedN(___tracy_hook_zone, #name, TracyIsStarted)
#else
#define REX_XAM_BODY_ZONE(name)
#endif

#define REX_XAM_BODY(name, function)                                                  \
  namespace {                                                                         \
  REX_FUNC(rex_xam_body_##name) {                                                     \
    REX_XAM_BODY_ZONE(name);                                                          \
    rex::ppc::GuestToHostThunk<function>(ctx, base);                                  \
  }                                                                                   \
  ::rex::xam::XAMBodyRegistrar rex_xam_registrar_##name{#name, &rex_xam_body_##name}; \
  }

#define REX_XAM_SHIM_FN(NAME, RET, ...)                                          \
  static_assert(::rex::kernel::shim::IsRegistered(#NAME),                        \
                "REX_XAM_SHIM_FN(" #NAME "): name is not in the shim registry"); \
  static RET NAME##_shim(__VA_ARGS__);                                           \
  REX_XAM_BODY(rexshim_##NAME, NAME##_shim) static RET NAME##_shim(__VA_ARGS__)
