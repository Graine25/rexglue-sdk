/**
 * @file        ppc/hook.h
 * @brief       Hook macros and typed hooks that wrap a recompiled function
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <atomic>
#include <cstring>
#include <format>
#include <tuple>
#include <type_traits>
#include <cstddef>
#include <string>
#include <utility>

#include <rex/memory/mapped_ptr.h>
#include <rex/platform.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/context.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/ppc/call.h>
#include <rex/types.h>
#include <rex/assert.h>
#include <rex/ppc/image.h>
#include <rex/utility.h>

#if __has_include("rex_variants.h")
#include "rex_variants.h"
#endif

#define REX_DETAIL_EXPAND_TEXT(name) #name

#define REX_DETAIL_EXPORT_DEFINE(name) extern "C" REX_DETAIL_ENTRY_EXPORT REX_FUNC(name)

#ifdef REX_VARIANTS

#define REX_DETAIL_HOOK_LIST(v) , v

#define REX_DETAIL_HOOK_EACH(M, name, first, ...)                                                 \
  REX_DETAIL_HOOK_SELECT(__VA_ARGS__, REX_DETAIL_HOOK_E8, REX_DETAIL_HOOK_E7, REX_DETAIL_HOOK_E6, \
                         REX_DETAIL_HOOK_E5, REX_DETAIL_HOOK_E4, REX_DETAIL_HOOK_E3,              \
                         REX_DETAIL_HOOK_E2, REX_DETAIL_HOOK_E1, )(M, name, __VA_ARGS__)

#define REX_DETAIL_HOOK_SELECT(_1, _2, _3, _4, _5, _6, _7, _8, NAME, ...) NAME

#define REX_DETAIL_HOOK_E1(M, n, a) M(n, a)
#define REX_DETAIL_HOOK_E2(M, n, a, ...) M(n, a) REX_DETAIL_HOOK_E1(M, n, __VA_ARGS__)
#define REX_DETAIL_HOOK_E3(M, n, a, ...) M(n, a) REX_DETAIL_HOOK_E2(M, n, __VA_ARGS__)
#define REX_DETAIL_HOOK_E4(M, n, a, ...) M(n, a) REX_DETAIL_HOOK_E3(M, n, __VA_ARGS__)
#define REX_DETAIL_HOOK_E5(M, n, a, ...) M(n, a) REX_DETAIL_HOOK_E4(M, n, __VA_ARGS__)
#define REX_DETAIL_HOOK_E6(M, n, a, ...) M(n, a) REX_DETAIL_HOOK_E5(M, n, __VA_ARGS__)
#define REX_DETAIL_HOOK_E7(M, n, a, ...) M(n, a) REX_DETAIL_HOOK_E6(M, n, __VA_ARGS__)
#define REX_DETAIL_HOOK_E8(M, n, a, ...) M(n, a) REX_DETAIL_HOOK_E7(M, n, __VA_ARGS__)

#define REX_DETAIL_HOOK_EACH_OF(M, name, ...) REX_DETAIL_HOOK_EACH(M, name, __VA_ARGS__)

#if defined(__ELF__)
#define REX_DETAIL_HOOK_KEEP __attribute__((used, retain))
#else
#define REX_DETAIL_HOOK_KEEP __attribute__((used))
#endif

#if defined(__APPLE__)

#define REX_DETAIL_HOOK_ALIAS(name, v)                                                      \
  extern "C" u8 rex_named_##v##_##name;                                                     \
  [[maybe_unused]] REX_DETAIL_HOOK_KEEP static const u8* const rex_hook_link_##v##_##name = \
      &rex_named_##v##_##name;                                                              \
  extern "C" __attribute__((visibility("hidden"))) REX_FUNC(name##_rex_hook);               \
  extern "C" REX_DETAIL_ENTRY_EXPORT REX_FUNC(v##_##name) {                                 \
    REX_MUSTTAIL return name##_rex_hook(ctx, base);                                         \
  }
#else

#define REX_DETAIL_HOOK_ALIAS(name, v)                                                      \
  extern "C" u8 rex_named_##v##_##name;                                                     \
  [[maybe_unused]] REX_DETAIL_HOOK_KEEP static const u8* const rex_hook_link_##v##_##name = \
      &rex_named_##v##_##name;                                                              \
  extern "C" REX_DETAIL_ENTRY_EXPORT __attribute__((alias(#name "_rex_hook"))) REX_FUNC(v##_##name)
#endif

#define REX_DETAIL_HOOK_ALIASES(name) \
  REX_DETAIL_HOOK_EACH_OF(REX_DETAIL_HOOK_ALIAS_ONE, name, REX_VARIANTS(REX_DETAIL_HOOK_LIST))

#if defined(__APPLE__)
#define REX_DETAIL_HOOK_ALIAS_ONE(name, v) REX_DETAIL_HOOK_ALIAS(name, v)
#else
#define REX_DETAIL_HOOK_ALIAS_ONE(name, v) REX_DETAIL_HOOK_ALIAS(name, v);
#endif

#define REX_DETAIL_HOOK_DEFINE(name) \
  REX_DETAIL_HOOK_ALIASES(name)      \
  extern "C" __attribute__((visibility("hidden"))) REX_FUNC(name##_rex_hook)

#define REX_DETAIL_DETOUR_HOST(name) REX_EXTERN(name);

#else

#define REX_DETAIL_HOOK_DEFINE(name) extern "C" REX_DETAIL_ENTRY_EXPORT REX_FUNC(name)
#define REX_DETAIL_DETOUR_HOST(name)

#endif

#ifdef REXGLUE_ENABLE_PROFILING
#include <tracy/Tracy.hpp>
#define REX_DETAIL_HOOK_BODY(define, subroutine, function, text) \
  define(subroutine) {                                           \
    ZoneNamedN(___tracy_hook_zone, text, TracyIsStarted);        \
    rex::ppc::GuestToHostThunk<function>(ctx, base);             \
  }
#else
#define REX_DETAIL_HOOK_BODY(define, subroutine, function, text) \
  define(subroutine) {                                           \
    rex::ppc::GuestToHostThunk<function>(ctx, base);             \
  }
#endif

/**
 * Hooks a recompiled function with a native C++ function that takes plain types.
 *
 * @param subroutine The recompiled function symbol.
 * @param function The native function the hook calls.
 *
 * @code
 * REX_HOOK(ExampleFunction, ExampleHook);
 * @endcode
 */
#define REX_HOOK(subroutine, function) \
  REX_DETAIL_HOOK_BODY(REX_DETAIL_HOOK_DEFINE, subroutine, function, #subroutine)

/**
 * Defines a raw hook with access to ctx and base.
 *
 * @param name The recompiled function symbol.
 *
 * @code
 * REX_HOOK_RAW(ExampleFunction) {
 *   ctx.r3.u64 = 0;
 * }
 * @endcode
 */
#define REX_HOOK_RAW(name) REX_DETAIL_HOOK_DEFINE(name)

#define REX_DETAIL_STUB_BODY(define, subroutine, text)                        \
  define(subroutine) {                                                        \
    static constinit ::std::atomic_flag rex_stub_seen_;                       \
    ::rex::log::detail::WriteStub(::rex::log::cpu, rex_stub_seen_, text, {}); \
  }

/**
 * Defines a stub that logs a warning on the first call and at Dev level on later calls.
 *
 * @param subroutine The recompiled function symbol.
 *
 * @code
 * REX_STUB(ExampleFunction);
 * @endcode
 */
#define REX_STUB(subroutine) REX_DETAIL_STUB_BODY(REX_DETAIL_HOOK_DEFINE, subroutine, #subroutine)

#define REX_DETAIL_STUB_LOG_BODY(define, subroutine, msg, text)                \
  define(subroutine) {                                                         \
    static constinit ::std::atomic_flag rex_stub_seen_;                        \
    ::rex::log::detail::WriteStub(::rex::log::cpu, rex_stub_seen_, text, msg); \
  }

/**
 * Defines a stub that logs a message on the first call and at Dev level on later calls.
 *
 * @param subroutine The recompiled function symbol.
 * @param msg The message logged with the stub.
 *
 * @code
 * REX_STUB_LOG(ExampleFunction, "skips the save");
 * @endcode
 */
#define REX_STUB_LOG(subroutine, msg) \
  REX_DETAIL_STUB_LOG_BODY(REX_DETAIL_HOOK_DEFINE, subroutine, msg, #subroutine)

#define REX_DETAIL_STUB_RETURN_BODY(define, subroutine, value, text)              \
  define(subroutine) {                                                            \
    static constinit ::std::atomic_flag rex_stub_seen_;                           \
    const auto rex_stub_value_ = (value);                                         \
    ::rex::log::detail::WriteStubValue(::rex::log::cpu, rex_stub_seen_, text,     \
                                       static_cast<::rex::u32>(rex_stub_value_)); \
    ctx.r3.u64 = rex_stub_value_;                                                 \
  }

/**
 * Defines a stub that returns a fixed value in r3 and logs it like REX_STUB.
 *
 * @param subroutine The recompiled function symbol.
 * @param value The value returned in r3.
 *
 * @code
 * REX_STUB_RETURN(ExampleFunction, 0);
 * @endcode
 */
#define REX_STUB_RETURN(subroutine, value) \
  REX_DETAIL_STUB_RETURN_BODY(REX_DETAIL_HOOK_DEFINE, subroutine, value, #subroutine)

/**
 * Defines a hook whose symbol a kernel export table links against.
 *
 * @param name The hook symbol.
 * @param function The host function the hook wraps.
 *
 * @code
 * REX_EXPORT(__imp__CloseHandle, rex::xam::CloseHandle_shim)
 * @endcode
 */
#define REX_EXPORT(name, function) \
  REX_DETAIL_HOOK_BODY(REX_DETAIL_EXPORT_DEFINE, name, function, REX_DETAIL_EXPAND_TEXT(name))

/**
 * Defines a stub whose symbol a kernel export table links against.
 *
 * @param name The hook symbol.
 *
 * @code
 * REX_EXPORT_STUB(__imp__AniBlockOnAnimation);
 * @endcode
 */
#define REX_EXPORT_STUB(name) \
  REX_DETAIL_STUB_BODY(REX_DETAIL_EXPORT_DEFINE, name, REX_DETAIL_EXPAND_TEXT(name))

/**
 * Defines a stub that returns a fixed value and whose symbol a kernel export table links against.
 *
 * @param name The hook symbol.
 * @param value The value returned in r3.
 *
 * @code
 * REX_EXPORT_STUB_RETURN(__imp__DmRegisterCommandProcessorEx, 0);
 * @endcode
 */
#define REX_EXPORT_STUB_RETURN(name, value) \
  REX_DETAIL_STUB_RETURN_BODY(REX_DETAIL_EXPORT_DEFINE, name, value, REX_DETAIL_EXPAND_TEXT(name))

/**
 * Declares a typed callable import of a recompiled function, with internal linkage so it cannot
 * collide with the generated weak alias on ELF.
 *
 * @param symbol The exact linker symbol to reference.
 * @param callable The name of the typed callable variable.
 * @param sig The function signature, such as u32(u32, u32).
 *
 * @code
 * REX_IMPORT(ExampleFunction, example_function, u32(u32, u32));
 * @endcode
 */
// NOLINTBEGIN(bugprone-macro-parentheses): callable is a declared name
#define REX_IMPORT(symbol, callable, sig)                          \
  REX_EXTERN(symbol);                                              \
  [[maybe_unused]] static rex::ppc::ImportFunction<sig> callable { \
    symbol                                                         \
  }
// NOLINTEND(bugprone-macro-parentheses)

namespace rex::ppc {

namespace detail {

struct DetourFrame {
  PPCContext* ctx;
  u8* base;
  u32 entry_r1;
  u64 entry_lr;
  bool ran_original;
  DetourFrame* previous;
};

REX_PPC_API DetourFrame*& GetInnermostDetourFrame();

REX_PPC_API std::string CheckDetourLocalWrites(const char* name, const PPCCodegenFlags& flags,
                                               const PPCContext& at_entry,
                                               const PPCContext& at_exit, std::atomic_flag& warned);

REX_PPC_API void CheckBoundDetourLocalWrites(const char* name, const PPCContext& at_entry,
                                             const PPCContext& at_exit, std::atomic_flag& warned);

REX_PPC_API bool CheckDetourArguments(const char* name, const PPCCallUsage& usage, u8 declared_gpr,
                                      u16 declared_fpr);

REX_PPC_API void CheckBoundDetourArguments(const char* name, PPCFunc* host, u8 declared_gpr,
                                           u16 declared_fpr);

struct DeclaredArguments {
  u8 gpr_mask;
  u16 fpr_mask;
};

template <typename Guest>
constexpr DeclaredArguments GetDeclaredArguments() {
  DeclaredArguments declared{};
  for (const ArgPlace& place : PlaceSignatureArgs(static_cast<Guest*>(nullptr))) {
    for (u32 slot = place.slot;
         slot < place.slot + place.slots && slot < ArgTranslator::kIntegerRegisters; ++slot) {
      declared.gpr_mask = static_cast<u8>(declared.gpr_mask | (1u << slot));
    }
    if (place.fpr >= 0) {
      declared.fpr_mask = static_cast<u16>(declared.fpr_mask | (1u << place.fpr));
    }
  }
  return declared;
}

template <typename F>
struct DetourBody;

template <typename R, typename... A>
struct DetourBody<R (*)(A...)> {
  static constexpr bool kContext = false;
  using Result = R;
  using Guest = R(A...);
  using Args = std::tuple<A...>;
};

template <typename R, typename... A>
struct DetourBody<R (*)(PPCContext&, A...)> {
  static constexpr bool kContext = true;
  using Result = R;
  using Guest = R(A...);
  using Args = std::tuple<A...>;
};

template <typename R, typename... Args>
R CallOriginal(DetourFrame& frame, PPCFunc& fn, Args... args) {
  static_assert(!HiddenReturnType<R>, "A detour cannot return a structure by value");
  PPCContext& ctx = *frame.ctx;
  u8* base = frame.base;
  frame.ran_original = true;
  auto arguments = std::make_tuple(args...);
  const u32 caller_r1 = ctx.r1.u32;
  const u64 caller_lr = ctx.lr;
  const bool opened = caller_r1 != frame.entry_r1;
  if (opened) {
    OpenCallFrame(ctx, base, (GetStackArgumentBytes<Args...>() + 15) & ~15u);
  }
  TranslateArgsToGuest(ctx, base, arguments);
  fn(ctx, base);
  if (opened) {
    ctx.r1.u32 = caller_r1;
    ctx.lr = caller_lr;
  }
  return LoadGuestResult<R>(base, ctx.r3, ctx.f1, ctx.v1, 0);
}

template <typename Guest, typename Args, size_t... I>
void ReadDetourArgs(PPCContext& ctx, u8* base, Args& args, std::index_sequence<I...>) noexcept {
  constexpr auto kPlaces = PlaceSignatureArgs(static_cast<Guest*>(nullptr));
  ((std::get<I>(args) =
        ArgTranslator::GetValue<std::tuple_element_t<I, Args>>(ctx, base, kPlaces[I])),
   ...);
}

class DetourScope : public rex::NonCopyable {
 public:
  DetourScope(PPCContext& ctx, u8* base, bool chained)
      : frame_{&ctx,   base,  ctx.r1.u32,
               ctx.lr, false, chained ? GetInnermostDetourFrame() : nullptr},
        context_previous_(ctx.detour_frame),
        chained_(chained) {
    if (chained_) {
      GetInnermostDetourFrame() = &frame_;
    }
    ctx.detour_frame = &frame_;
  }

  ~DetourScope() {
    frame_.ctx->r1.u32 = frame_.entry_r1;
    frame_.ctx->lr = frame_.entry_lr;
    frame_.ctx->detour_frame = context_previous_;
    if (chained_) {
      GetInnermostDetourFrame() = frame_.previous;
    }
  }

  const DetourFrame& GetFrame() const { return frame_; }

 private:
  DetourFrame frame_;
  DetourFrame* context_previous_;
  bool chained_;
};

}  // namespace detail

/** Typed callable for the original of a detoured function. Declared by REX_DETOUR. */
template <typename Sig>
struct DetourOriginal;

/** The original of a detoured function of signature R(Args...). */
template <typename R, typename... Args>
struct DetourOriginal<R(Args...)> {
  PPCFunc& fn;

  constexpr explicit DetourOriginal(PPCFunc& original) noexcept : fn(original) {}

  /**
   * Runs the original on the live context of the running detour, so its other results stay in the
   * registers.
   */
  R operator()(Args... args) const {
    detail::DetourFrame* frame = detail::GetInnermostDetourFrame();
    REX_ASSERT(frame != nullptr, "A detour original was called outside a detour body");
    return detail::CallOriginal<R>(*frame, fn, args...);
  }
};

/** The original of a detoured function whose body takes the context first. */
template <typename R, typename... Args>
struct DetourOriginal<R(PPCContext&, Args...)> {
  PPCFunc& fn;

  constexpr explicit DetourOriginal(PPCFunc& original) noexcept : fn(original) {}

  /** Runs the original on the register file of the running detour. */
  R operator()(PPCContext& ctx, Args... args) const {
    detail::DetourFrame* frame = ctx.detour_frame;
    REX_ASSERT(frame != nullptr, "A detour original was called outside a detour body");
    return detail::CallOriginal<R>(*frame, this->fn, args...);
  }
};

/**
 * Runs a detour body for a recompiled function.
 *
 * @tparam Body The detour body, optionally taking the context first.
 * @param host The hook, as the image maps it.
 */
template <auto Body>
__attribute__((noinline)) void RunDetour(PPCContext& ctx, u8* base, const char* name,
                                         [[maybe_unused]] PPCFunc* host) {
  using Traits = detail::DetourBody<decltype(Body)>;
  using R = Traits::Result;
  static_assert(!HiddenReturnType<R>, "A detour cannot return a structure by value");

  detail::CheckHookContext(ctx, name);
  if (ctx.stop_requested && ctx.stop_requested->load(std::memory_order_acquire)) {
    throw rex::ThreadStop{};
  }
#if !REX_PLATFORM_WIN32
  const rex::platform::HostCallDepth host_call_depth;
#endif
  typename Traits::Args args;
  detail::ReadDetourArgs<typename Traits::Guest>(
      ctx, base, args, std::make_index_sequence<std::tuple_size_v<typename Traits::Args>>());

#ifndef NDEBUG
  static constinit std::atomic_flag warned;
  static constinit std::atomic_flag arguments_checked;
  const PPCContext at_entry = ctx;
  if (!arguments_checked.test_and_set()) {
    constexpr detail::DeclaredArguments kDeclared =
        detail::GetDeclaredArguments<typename Traits::Guest>();
    detail::CheckBoundDetourArguments(name, host, kDeclared.gpr_mask, kDeclared.fpr_mask);
  }
#endif
  detail::DetourScope scope(ctx, base, !Traits::kContext);

  auto invoke = [&]() -> R {
    if constexpr (Traits::kContext) {
      return std::apply([&](auto&... values) -> R { return Body(ctx, values...); }, args);
    } else {
      return std::apply(Body, args);
    }
  };
  auto check_exit = [&] {
#ifndef NDEBUG
    const detail::DetourFrame& frame = scope.GetFrame();
    if (!frame.ran_original) {
      REXCPU_ERROR("REX_DETOUR {} returned without running its original", name);
    }
    REX_ASSERT(frame.ran_original, "REX_DETOUR returned without running its original");
    if (ctx.r1.u32 != frame.entry_r1) {
      REXCPU_ERROR("REX_DETOUR {} left a StackFrame open, r1 is {:#x} and was {:#x}", name,
                   ctx.r1.u32, frame.entry_r1);
    }
    REX_ASSERT(ctx.r1.u32 == frame.entry_r1, "REX_DETOUR left a StackFrame open");
    if (ctx.r2.u64 != at_entry.r2.u64) {
      REXCPU_ERROR("REX_DETOUR {} changed r2", name);
    }
    REX_ASSERT(ctx.r2.u64 == at_entry.r2.u64, "REX_DETOUR changed r2");
    if (ctx.r13.u64 != at_entry.r13.u64) {
      REXCPU_ERROR("REX_DETOUR {} changed r13", name);
    }
    REX_ASSERT(ctx.r13.u64 == at_entry.r13.u64, "REX_DETOUR changed r13");
    detail::CheckBoundDetourLocalWrites(name, at_entry, ctx, warned);
#else
    (void)name;
#endif
  };
  if constexpr (std::is_void_v<R>) {
    invoke();
    asm volatile("" ::: "memory");
    check_exit();
  } else {
    auto result = invoke();
    asm volatile("" ::: "memory");
    check_exit();
    StoreHostResult(ctx, base, 0, result);
  }
  if (ctx.stop_requested && ctx.stop_requested->load(std::memory_order_acquire)) {
    throw rex::ThreadStop{};
  }
}

}  // namespace rex::ppc

#ifdef REXGLUE_ENABLE_PROFILING
#define REX_DETAIL_DETOUR_ZONE(name) ZoneNamedN(___tracy_hook_zone, #name, TracyIsStarted);
#else
#define REX_DETAIL_DETOUR_ZONE(name)
#endif

/**
 * Defines a typed hook whose body reads the arguments as parameters and calls original(args...) on
 * every path, or original(ctx, args...) when the first parameter is PPCContext& ctx. No detour
 * stays running across a guest SwitchToFiber, since the detour chain is thread local.
 *
 * @param name The recompiled function symbol.
 * @param Ret The return type, written to r3 or f1 for the caller.
 * @param params The parameter list in parentheses, with names.
 *
 * @code
 * REX_DETOUR(ExampleFunction, u32, (u32 count)) {
 *   return original(count + 1) + 1;
 * }
 * @endcode
 */
// NOLINTBEGIN(bugprone-macro-parentheses): Ret and params declare a function
#define REX_DETOUR(name, Ret, params)                                                 \
  REX_EXTERN(__imp__##name);                                                          \
  struct name##_rex_detour {                                                          \
    static inline const rex::ppc::DetourOriginal<Ret params> original{__imp__##name}; \
    static Ret Body params;                                                           \
  };                                                                                  \
  REX_DETAIL_DETOUR_HOST(name)                                                        \
  REX_HOOK_RAW(name) {                                                                \
    REX_DETAIL_DETOUR_ZONE(name)                                                      \
    rex::ppc::RunDetour<&name##_rex_detour::Body>(ctx, base, #name, name);            \
  }                                                                                   \
  Ret name##_rex_detour::Body params
// NOLINTEND(bugprone-macro-parentheses)
