/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   SystemRuntimeHooks.hpp
 *
 * Layer 2 World1 syscall dispatch hook table enabling Api/System, Api/Ipc,
 * and Api/Storage runtimes to forward operations through a registered call-gate
 * backend (standalone `.gbx` World1 runtime or host test mock) without
 * including any Kernel/ headers.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Binary layout of SystemCallFrame mirrors frozen GbxSystemCallFrame V1.
 *   - Lock-free atomic pointer publication; zero dynamic allocation.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::system
{

// Mirrors frozen GbxSystemCallFrame layout without depending on Kernel/Abi headers.
struct SystemCallFrame
{
    std::uint32_t syscallNumber{0U};
    std::uint32_t flags{0U};
    std::uintptr_t arg0{0U};
    std::uintptr_t arg1{0U};
    std::uintptr_t arg2{0U};
    std::uintptr_t arg3{0U};
    std::uintptr_t arg4{0U};
    std::uintptr_t arg5{0U};
};

static_assert(std::is_trivially_copyable_v<SystemCallFrame>);

// Matches C2x GbxCallGateInvokeFn signature (0 = Ok, negative = StatusCode).
using SystemSyscallInvokeFn = std::int32_t (*)(void* context, const SystemCallFrame* frame,
                                               std::uintptr_t* outValue0,
                                               std::uintptr_t* outValue1);

// Registered World1 runtime dispatch table installed by GbxWorld1AppEntry or host tests.
struct SystemRuntimeHooks
{
    void* context{nullptr};
    SystemSyscallInvokeFn invoke{nullptr};
};

// Frozen V1 syscall opcodes mirrored 1:1 from Kernel/Abi/Core/SystemCallGate.h.
namespace syscall_op
{

inline constexpr std::uint32_t kHandleClose = 0x0001U;
inline constexpr std::uint32_t kHandleDuplicate = 2U;
inline constexpr std::uint32_t kHandleInfo = 3U;
inline constexpr std::uint32_t kHandleReplace = 14U;
inline constexpr std::uint32_t kClockRead = 0x0004U;
inline constexpr std::uint32_t kSystemInfo = 0x0008U;

inline constexpr std::uint32_t kWaitSetCreate = 0x0100U;
inline constexpr std::uint32_t kWaitSetAdd = 0x0101U;
inline constexpr std::uint32_t kWaitSetRemove = 0x0102U;
inline constexpr std::uint32_t kWaitSetWait = 0x0103U;
inline constexpr std::uint32_t kWaitSetPostPulse = 0x0104U;
inline constexpr std::uint32_t kTimerCreate = 0x0110U;
inline constexpr std::uint32_t kTimerArm = 0x0111U;
inline constexpr std::uint32_t kTimerCancel = 0x0112U;
inline constexpr std::uint32_t kTimerQuery = 0x0113U;
inline constexpr std::uint32_t kFutexWait = 0x0120U;
inline constexpr std::uint32_t kFutexWake = 0x0121U;
inline constexpr std::uint32_t kFutexRequeue = 0x0122U;
inline constexpr std::uint32_t kEventCreate = 0x0130U;
inline constexpr std::uint32_t kEventPairCreate = 0x0131U;
inline constexpr std::uint32_t kObjectSignal = 0x0132U;
inline constexpr std::uint32_t kObjectSignalPeer = 0x0133U;
inline constexpr std::uint32_t kSemaphoreCreate = 0x0134U;
inline constexpr std::uint32_t kSemaphorePost = 0x0135U;
inline constexpr std::uint32_t kSemaphoreWait = 0x0136U;

inline constexpr std::uint32_t kProcessExit = 0x0304U;

inline constexpr std::uint32_t kChannelCreatePair = 0x0400U;
inline constexpr std::uint32_t kChannelSendReceive = 0x0401U;
inline constexpr std::uint32_t kChannelReceive = 0x0402U;
inline constexpr std::uint32_t kChannelReply = 0x0403U;
inline constexpr std::uint32_t kChannelSendPulse = 0x0404U;
inline constexpr std::uint32_t kChannelSendAsync = 0x0405U;
inline constexpr std::uint32_t kEndpointConnect = 0x0407U;
inline constexpr std::uint32_t kPortCreate = 0x0408U;
inline constexpr std::uint32_t kBootstrapEndpointBind = 0x0410U;
inline constexpr std::uint32_t kBootstrapEndpointLookup = 0x0411U;

inline constexpr std::uint32_t kVfsOpen = 0x0500U;
inline constexpr std::uint32_t kVfsReadv = 0x0501U;
inline constexpr std::uint32_t kVfsWritev = 0x0502U;
inline constexpr std::uint32_t kVfsSeek = 0x0503U;
inline constexpr std::uint32_t kVfsStat = 0x0504U;
inline constexpr std::uint32_t kVfsIoctl = 0x0505U;
inline constexpr std::uint32_t kVfsSync = 0x0506U;
inline constexpr std::uint32_t kVfsReadDirectory = 0x0507U;
inline constexpr std::uint32_t kVfsCreateDirectory = 0x0508U;
inline constexpr std::uint32_t kVfsUnlink = 0x0509U;
inline constexpr std::uint32_t kVfsRename = 0x050AU;
inline constexpr std::uint32_t kVfsAdvisoryLock = 0x050EU;
inline constexpr std::uint32_t kVfsWatchCreate = 0x050FU;

} // namespace syscall_op

// Output metadata block passed via arg5 for VFS directory batch syscalls.
struct DirectoryBatchSyscallOut
{
    std::uint64_t nextCookie{0ULL};
    bool reachedEnd{false};
};

[[nodiscard]] inline std::atomic<const SystemRuntimeHooks*>& SystemRuntimeHooksSlot() noexcept
{
    static std::atomic<const SystemRuntimeHooks*> g_slot{nullptr};
    return g_slot;
}

inline void SetSystemRuntimeHooks(const SystemRuntimeHooks* hooks) noexcept
{
    SystemRuntimeHooksSlot().store(hooks, std::memory_order_release);
}

[[nodiscard]] inline const SystemRuntimeHooks* GetSystemRuntimeHooks() noexcept
{
    return SystemRuntimeHooksSlot().load(std::memory_order_acquire);
}

[[nodiscard]] inline bool HasSystemRuntimeHooks() noexcept
{
    const SystemRuntimeHooks* hooks = GetSystemRuntimeHooks();
    return hooks != nullptr && hooks->invoke != nullptr;
}

[[nodiscard]] inline std::uintptr_t Lo32(std::uint64_t value) noexcept
{
    return static_cast<std::uintptr_t>(value & 0xFFFFFFFFULL);
}

[[nodiscard]] inline std::uintptr_t Hi32(std::uint64_t value) noexcept
{
    return static_cast<std::uintptr_t>((value >> 32U) & 0xFFFFFFFFULL);
}

[[nodiscard]] inline std::uint64_t JoinU64(std::uintptr_t lo, std::uintptr_t hi) noexcept
{
    return (static_cast<std::uint64_t>(hi) << 32U) | static_cast<std::uint64_t>(lo);
}

[[nodiscard]] inline foundation::Status
DispatchSystemCall(const SystemCallFrame& frame, std::uintptr_t* outValue0 = nullptr,
                   std::uintptr_t* outValue1 = nullptr) noexcept
{
    const SystemRuntimeHooks* hooks = GetSystemRuntimeHooks();
    if (hooks == nullptr || hooks->invoke == nullptr)
    {
        return foundation::Status{foundation::StatusCode::NotSupported};
    }
    const std::int32_t rc = hooks->invoke(hooks->context, &frame, outValue0, outValue1);
    return foundation::Status{rc};
}

[[nodiscard]] inline std::uintptr_t HookPtr(const void* ptr) noexcept
{
    return reinterpret_cast<std::uintptr_t>(ptr);
}

[[nodiscard]] inline std::uint64_t HookDeadlineNs(foundation::Deadline deadline) noexcept
{
    return deadline.is_infinite() ? 0xFFFFFFFFFFFFFFFFULL : deadline.absolute_nanoseconds();
}

[[nodiscard]] inline foundation::Status
InvokeSyscallFrame(std::uint32_t op, std::uint32_t flags, std::uintptr_t a0 = 0U,
                   std::uintptr_t a1 = 0U, std::uintptr_t a2 = 0U, std::uintptr_t a3 = 0U,
                   std::uintptr_t a4 = 0U, std::uintptr_t a5 = 0U, std::uintptr_t* out0 = nullptr,
                   std::uintptr_t* out1 = nullptr) noexcept
{
    return DispatchSystemCall(SystemCallFrame{op, flags, a0, a1, a2, a3, a4, a5}, out0, out1);
}

[[nodiscard]] inline foundation::Expected<std::uintptr_t>
InvokeSyscallHandle(std::uint32_t op, std::uint32_t flags = 0U, std::uintptr_t a0 = 0U,
                    std::uintptr_t a1 = 0U, std::uintptr_t a2 = 0U) noexcept
{
    std::uintptr_t raw = 0U;
    const foundation::Status st = InvokeSyscallFrame(op, flags, a0, a1, a2, 0U, 0U, 0U, &raw);
    if (!st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (raw == 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    return raw;
}

[[nodiscard]] inline foundation::Expected<std::uint64_t>
InvokeSyscallU64(bool validHandle, std::uint32_t op, std::uint32_t flags, std::uintptr_t handle,
                 std::uintptr_t a1 = 0U, std::uintptr_t a2 = 0U) noexcept
{
    if (!validHandle)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    std::uintptr_t lo = 0U;
    std::uintptr_t hi = 0U;
    const foundation::Status st =
        InvokeSyscallFrame(op, flags, handle, a1, a2, 0U, 0U, 0U, &lo, &hi);
    return st.is_ok() ? foundation::Expected<std::uint64_t>{JoinU64(lo, hi)}
                      : foundation::unexpected(st);
}

template <typename OutT>
[[nodiscard]] inline foundation::Expected<OutT>
InvokeSyscallOutStruct(bool validHandle, std::uint32_t op, std::uint32_t flags, std::uintptr_t a0,
                       std::uintptr_t a1 = 0U, std::uintptr_t a2 = 0U) noexcept
{
    if (!validHandle)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    OutT out{};
    const foundation::Status st = InvokeSyscallFrame(op, flags, a0, a1, a2, HookPtr(&out));
    return st.is_ok() ? foundation::Expected<OutT>{out} : foundation::unexpected(st);
}

[[nodiscard]] inline foundation::Status InvokeSyscallOnHandle(bool validHandle, std::uint32_t op,
                                                              std::uint32_t flags,
                                                              std::uintptr_t handle,
                                                              std::uintptr_t a1 = 0U,
                                                              std::uintptr_t a2 = 0U) noexcept
{
    return validHandle ? InvokeSyscallFrame(op, flags, handle, a1, a2)
                       : foundation::Status{foundation::StatusCode::InvalidHandle};
}

[[nodiscard]] inline foundation::Status InvokeSignalUpdate(bool valid, std::uintptr_t raw,
                                                           std::uint32_t clr, std::uint32_t set,
                                                           std::uint32_t op,
                                                           std::uint32_t allowed) noexcept
{
    if (!valid)
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (((clr | set) & ~allowed) != 0U)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    return InvokeSyscallFrame(op, 0U, raw, clr, set);
}

[[nodiscard]] inline foundation::Expected<bool> InvokeSignalQueryBit(bool valid, std::uintptr_t raw,
                                                                     std::uint32_t bit) noexcept
{
    if (!valid)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    std::uintptr_t bits = 0U;
    const foundation::Status st =
        InvokeSyscallFrame(syscall_op::kObjectSignal, 1U, raw, 0U, 0U, 0U, 0U, 0U, &bits);
    return st.is_ok() ? foundation::Expected<bool>{(bits & bit) != 0U} : foundation::unexpected(st);
}

[[nodiscard]] inline foundation::Status InvokeSignalWait(bool valid, std::uintptr_t raw,
                                                         std::uint32_t mask,
                                                         foundation::Deadline dl,
                                                         std::uintptr_t* obs = nullptr) noexcept
{
    if (!valid)
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    const std::uint64_t ns = HookDeadlineNs(dl);
    return InvokeSyscallFrame(syscall_op::kObjectSignal, 2U, raw, mask, Lo32(ns), Hi32(ns), 0U, 0U,
                              obs);
}

// Scoped RAII installer restoring the previous runtime hook table on exit.
class ScopedSystemRuntimeHooks
{
public:
    explicit ScopedSystemRuntimeHooks(const SystemRuntimeHooks* hooks) noexcept
        : m_previous(SystemRuntimeHooksSlot().exchange(hooks, std::memory_order_acq_rel))
    {
    }

    ScopedSystemRuntimeHooks(const ScopedSystemRuntimeHooks&) = delete;
    ScopedSystemRuntimeHooks& operator=(const ScopedSystemRuntimeHooks&) = delete;
    ScopedSystemRuntimeHooks(ScopedSystemRuntimeHooks&&) = delete;
    ScopedSystemRuntimeHooks& operator=(ScopedSystemRuntimeHooks&&) = delete;

    ~ScopedSystemRuntimeHooks() noexcept { SetSystemRuntimeHooks(m_previous); }

private:
    const SystemRuntimeHooks* m_previous{nullptr};
};

} // namespace gbx::api::system
