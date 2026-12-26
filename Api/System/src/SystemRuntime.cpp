/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   SystemRuntime.cpp
 *
 * Unattached World1 system runtime stubs for Event, EventPair, Semaphore,
 * Timer, DynamicLibrary, WaitSet coroutine helpers, and user sync primitives.
 * Validates handles and arguments before returning NotSupported.
 */

#include "gbx/Api/System/DynamicLibrary.hpp"
#include "gbx/Api/System/Event.hpp"
#include "gbx/Api/System/EventPair.hpp"
#include "gbx/Api/System/Semaphore.hpp"
#include "gbx/Api/System/Timer.hpp"
#include "gbx/Api/System/UserConditionVariable.hpp"
#include "gbx/Api/System/UserMutex.hpp"
#include "gbx/Api/System/WaitSet.hpp"

namespace gbx::api::system
{

namespace
{

[[nodiscard]] foundation::Status Unattached() noexcept
{
    return foundation::Status{foundation::StatusCode::NotSupported};
}

[[nodiscard]] foundation::Status GateHandle(bool valid) noexcept
{
    return valid ? Unattached() : foundation::Status{foundation::StatusCode::InvalidHandle};
}

} // namespace

// Event unattached kernel call gates

foundation::Expected<Event> Event::create(EventResetMode, bool) noexcept
{
    return foundation::unexpected(Unattached());
}

foundation::Status Event::update_signals(SignalMask clearedSignals,
                                         SignalMask assertedSignals) const noexcept
{
    if (!is_valid())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (!is_valid_user_signal_mask(clearedSignals) || !is_valid_user_signal_mask(assertedSignals))
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    return Unattached();
}

foundation::Status Event::signal(SignalMask assertedSignals) const noexcept
{
    return update_signals(SignalMask{}, assertedSignals);
}

foundation::Status Event::clear(SignalMask clearedSignals) const noexcept
{
    return update_signals(clearedSignals, SignalMask{});
}

foundation::Expected<bool> Event::is_signaled() const noexcept
{
    return foundation::unexpected(GateHandle(is_valid()));
}

foundation::Status Event::wait(foundation::Deadline) const noexcept
{
    return GateHandle(is_valid());
}

// EventPair / EventPairEndpoint unattached kernel call gates

foundation::Expected<EventPair> EventPair::create() noexcept
{
    return foundation::unexpected(Unattached());
}

foundation::Status EventPairEndpoint::signal_peer(SignalMask assertedOnPeer,
                                                  SignalMask clearedOnPeer) const noexcept
{
    if (!is_valid())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (!is_valid_user_signal_mask(assertedOnPeer) || !is_valid_user_signal_mask(clearedOnPeer))
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    return Unattached();
}

foundation::Status
EventPairEndpoint::update_local_signals(SignalMask clearedLocally,
                                        SignalMask assertedLocally) const noexcept
{
    if (!is_valid())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (!is_valid_user_signal_mask(clearedLocally) || !is_valid_user_signal_mask(assertedLocally))
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    return Unattached();
}

foundation::Expected<bool> EventPairEndpoint::is_peer_closed() const noexcept
{
    return foundation::unexpected(GateHandle(is_valid()));
}

foundation::Expected<SignalMask> EventPairEndpoint::wait(SignalMask,
                                                         foundation::Deadline) const noexcept
{
    return foundation::unexpected(GateHandle(is_valid()));
}

// Semaphore unattached kernel call gates

foundation::Expected<Semaphore> Semaphore::create(std::uint32_t initialCount,
                                                  std::uint32_t maximumCount) noexcept
{
    if (maximumCount == 0U || initialCount > maximumCount)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return foundation::unexpected(Unattached());
}

foundation::Status Semaphore::post(std::uint32_t releaseCount) const noexcept
{
    if (!is_valid())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (releaseCount == 0U)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    return Unattached();
}

foundation::Status Semaphore::wait(foundation::Deadline) const noexcept
{
    return GateHandle(is_valid());
}

foundation::Expected<bool> Semaphore::try_wait() const noexcept
{
    return foundation::unexpected(GateHandle(is_valid()));
}

// Timer unattached kernel call gates

foundation::Expected<Timer> Timer::create(ClockKind, TimerSlackPolicy, TimerOptions) noexcept
{
    return foundation::unexpected(Unattached());
}

foundation::Status Timer::arm_oneshot(foundation::Deadline, foundation::Duration) const noexcept
{
    return GateHandle(is_valid());
}

foundation::Status Timer::arm_periodic_at(foundation::Deadline, foundation::Duration period,
                                          foundation::Duration) const noexcept
{
    if (!is_valid())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (period.nanoseconds() <= 0 || period.is_infinite())
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    return Unattached();
}

foundation::Status Timer::cancel() const noexcept
{
    return GateHandle(is_valid());
}

foundation::Expected<foundation::Duration> Timer::remaining() const noexcept
{
    return foundation::unexpected(GateHandle(is_valid()));
}

foundation::Expected<TimerSnapshot> Timer::inspect_timer() const noexcept
{
    return foundation::unexpected(GateHandle(is_valid()));
}

foundation::Expected<std::uint64_t> Timer::wait_expiration(foundation::Deadline) const noexcept
{
    return foundation::unexpected(GateHandle(is_valid()));
}

// DynamicLibrary unattached kernel call gates

foundation::Expected<DynamicLibrary>
DynamicLibrary::load(std::string_view nameOrPath, LibraryVersion, LibraryCodePlacement) noexcept
{
    if (nameOrPath.empty())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return foundation::unexpected(Unattached());
}

foundation::Expected<DynamicLibrary> DynamicLibrary::load_from_file(BorrowedHandle openFile,
                                                                    LibraryVersion,
                                                                    LibraryCodePlacement) noexcept
{
    return foundation::unexpected(GateHandle(openFile.is_valid()));
}

foundation::Expected<std::size_t>
DynamicLibrary::enumerate_loaded_libraries(std::span<LoadedLibraryInfo>) noexcept
{
    return foundation::unexpected(Unattached());
}

foundation::Expected<std::uintptr_t>
DynamicLibrary::resolve_symbol_by_name(std::string_view symbolName) const noexcept
{
    if (!is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (symbolName.empty())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return foundation::unexpected(Unattached());
}

foundation::Expected<std::uintptr_t>
DynamicLibrary::resolve_symbol_by_ordinal(std::uint32_t exportOrdinal) const noexcept
{
    if (!is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (exportOrdinal == 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return foundation::unexpected(Unattached());
}

foundation::Expected<LoadedLibraryInfo> DynamicLibrary::library_info() const noexcept
{
    return foundation::unexpected(GateHandle(is_valid()));
}

foundation::Status DynamicLibrary::unload_raw_library(RawHandleValue rawHandle) noexcept
{
    return GateHandle(rawHandle != kInvalidRawHandle);
}

// WaitSet coroutine helpers (unattached kernel call gates)

coroutines::Task<foundation::Expected<ReadyEvent>>
async_wait_handle_once(EventLoop&, BorrowedHandle target, SignalMask, foundation::Deadline) noexcept
{
    co_return foundation::unexpected(GateHandle(target.is_valid()));
}

coroutines::Task<foundation::Expected<ReadyEvent>>
async_wait_handle_once(BorrowedHandle target, SignalMask, foundation::Deadline, EventLoop*) noexcept
{
    co_return foundation::unexpected(GateHandle(target.is_valid()));
}

coroutines::Task<foundation::Expected<ReadyEvent>>
async_wait_handle_once(BorrowedHandle target, SignalMask, foundation::Deadline,
                       coroutines::IAsyncExecutor*) noexcept
{
    co_return foundation::unexpected(GateHandle(target.is_valid()));
}

// UserMutex / UserConditionVariable unattached kernel call gates

foundation::Status UserMutex::lock_contended_slow(std::uint32_t, foundation::Deadline) noexcept
{
    return Unattached();
}

void UserMutex::unlock_contended_slow(std::uint32_t) noexcept {}

foundation::Status UserConditionVariable::wait_on_mutex(UserMutex&, foundation::Deadline) noexcept
{
    return Unattached();
}

void UserConditionVariable::wake_waiters(std::uint32_t, UserMutex*) noexcept {}

} // namespace gbx::api::system
