/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   SystemRuntime.cpp
 *
 * World1 system runtime dispatching Event, EventPair, Semaphore, Timer, WaitSet,
 * SystemClock::now_monotonic, UserMutex, and UserConditionVariable through
 * registered SystemRuntimeHooks (returning NotSupported when unattached).
 */

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Api/System/DynamicLibrary.hpp"
#include "gbx/Api/System/Event.hpp"
#include "gbx/Api/System/EventPair.hpp"
#include "gbx/Api/System/Semaphore.hpp"
#include "gbx/Api/System/SystemRuntimeHooks.hpp"
#include "gbx/Api/System/Timer.hpp"
#include "gbx/Api/System/UserConditionVariable.hpp"
#include "gbx/Api/System/UserMutex.hpp"
#include "gbx/Api/System/WaitSet.hpp"

#if defined(__GNUC__) || defined(__clang__)
#define GBX_WEAK_RUNTIME __attribute__((weak))
#else
#define GBX_WEAK_RUNTIME
#endif

namespace gbx::api::system
{
namespace
{
using namespace foundation;
namespace op = syscall_op;
constexpr std::uint32_t kAllowedSig = Event::allowed_user_signals().bits();
Status Gate(bool ok) noexcept
{
    return Status{ok ? StatusCode::NotSupported : StatusCode::InvalidHandle};
}
Expected<DescriptorHandle> NewObj(std::uint32_t code, std::uintptr_t a0 = 0U,
                                  std::uintptr_t a1 = 0U, std::uintptr_t a2 = 0U) noexcept
{
    const auto r = InvokeSyscallHandle(code, 0U, a0, a1, a2);
    return r ? Expected<DescriptorHandle>{DescriptorHandle::adopt_raw(
                   static_cast<RawHandleValue>(r.value()))}
             : unexpected(r.error());
}
} // namespace

GBX_WEAK_RUNTIME MonotonicTime SystemClock::now_monotonic() noexcept
{
    const auto t = InvokeSyscallU64(true, op::kClockRead, 0U, 0U);
    return t ? MonotonicTime{t.value()} : MonotonicTime{0ULL};
}
Expected<Event> Event::create(EventResetMode reset_mode, bool initially_signaled) noexcept
{
    auto h = NewObj(op::kEventCreate, static_cast<std::uintptr_t>(reset_mode),
                    initially_signaled ? 1U : 0U);
    return h ? Expected<Event>{Event{std::move(h.value()), reset_mode}} : unexpected(h.error());
}
Status Event::update_signals(SignalMask cleared_signals, SignalMask asserted_signals) const noexcept
{
    return InvokeSignalUpdate(is_valid(), handle_.raw_value(), cleared_signals.bits(),
                              asserted_signals.bits(), op::kObjectSignal, kAllowedSig);
}
Status Event::signal(SignalMask asserted_signals) const noexcept
{
    return update_signals(SignalMask{}, asserted_signals);
}
Status Event::clear(SignalMask cleared_signals) const noexcept
{
    return update_signals(cleared_signals, SignalMask{});
}
Expected<bool> Event::is_signaled() const noexcept
{
    return InvokeSignalQueryBit(is_valid(), handle_.raw_value(),
                                static_cast<std::uint32_t>(WaitSignal::Readable));
}
Status Event::wait(Deadline deadline) const noexcept
{
    return InvokeSignalWait(is_valid(), handle_.raw_value(),
                            static_cast<std::uint32_t>(WaitSignal::Readable), deadline);
}
Expected<EventPair> EventPair::create() noexcept
{
    std::uintptr_t r0 = 0U, r1 = 0U;
    const Status st =
        InvokeSyscallFrame(op::kEventPairCreate, 0U, 0U, 0U, 0U, 0U, 0U, 0U, &r0, &r1);
    return !st.is_ok()
               ? unexpected(st)
               : ((r0 == kInvalidRawHandle || r1 == kInvalidRawHandle)
                      ? unexpected(Status{StatusCode::InvalidHandle})
                      : Expected<EventPair>{EventPair{EventPairEndpoint{DescriptorHandle::adopt_raw(
                                                          static_cast<RawHandleValue>(r0))},
                                                      EventPairEndpoint{DescriptorHandle::adopt_raw(
                                                          static_cast<RawHandleValue>(r1))}}});
}
Status EventPairEndpoint::signal_peer(SignalMask asserted_on_peer,
                                      SignalMask cleared_on_peer) const noexcept
{
    return InvokeSignalUpdate(is_valid(), handle_.raw_value(), cleared_on_peer.bits(),
                              asserted_on_peer.bits(), op::kObjectSignalPeer, kAllowedSig);
}
Status EventPairEndpoint::update_local_signals(SignalMask cleared_locally,
                                               SignalMask asserted_locally) const noexcept
{
    return InvokeSignalUpdate(is_valid(), handle_.raw_value(), cleared_locally.bits(),
                              asserted_locally.bits(), op::kObjectSignal, kAllowedSig);
}
Expected<bool> EventPairEndpoint::is_peer_closed() const noexcept
{
    return InvokeSignalQueryBit(is_valid(), handle_.raw_value(),
                                static_cast<std::uint32_t>(WaitSignal::PeerClosed));
}
Expected<SignalMask> EventPairEndpoint::wait(SignalMask watched_signals,
                                             Deadline deadline) const noexcept
{
    std::uintptr_t obs = 0U;
    const Status st =
        InvokeSignalWait(is_valid(), handle_.raw_value(), watched_signals.bits(), deadline, &obs);
    return st.is_ok() ? Expected<SignalMask>{SignalMask{static_cast<std::uint32_t>(obs)}}
                      : unexpected(st);
}
Expected<Semaphore> Semaphore::create(std::uint32_t initial_count,
                                      std::uint32_t maximum_count) noexcept
{
    if (maximum_count == 0U || initial_count > maximum_count)
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    auto h = NewObj(op::kSemaphoreCreate, initial_count, maximum_count);
    return h ? Expected<Semaphore>{Semaphore{std::move(h.value()), maximum_count}}
             : unexpected(h.error());
}
Status Semaphore::post(std::uint32_t release_count) const noexcept
{
    return !is_valid()
               ? Status{StatusCode::InvalidHandle}
               : ((release_count == 0U) ? Status{StatusCode::InvalidArgument}
                                        : InvokeSyscallFrame(op::kSemaphorePost, 0U,
                                                             handle_.raw_value(), release_count));
}
Status Semaphore::wait(Deadline deadline) const noexcept
{
    const std::uint64_t ns = HookDeadlineNs(deadline);
    return InvokeSyscallOnHandle(is_valid(), op::kSemaphoreWait, 0U, handle_.raw_value(), Lo32(ns),
                                 Hi32(ns));
}
Expected<bool> Semaphore::try_wait() const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    const Status st = InvokeSyscallFrame(op::kSemaphoreWait, 1U, handle_.raw_value());
    return st.is_ok()
               ? Expected<bool>{true}
               : ((st.code() == StatusCode::WouldBlock) ? Expected<bool>{false} : unexpected(st));
}
Expected<Timer> Timer::create(ClockKind clock_kind, TimerSlackPolicy slack_policy,
                              TimerOptions options) noexcept
{
    auto h = NewObj(op::kTimerCreate, static_cast<std::uintptr_t>(clock_kind),
                    static_cast<std::uintptr_t>(slack_policy), options.bits());
    return h ? Expected<Timer>{Timer{std::move(h.value()), clock_kind, slack_policy, options}}
             : unexpected(h.error());
}
Status Timer::arm_oneshot(Deadline deadline, Duration slack) const noexcept
{
    const std::uint64_t dl = HookDeadlineNs(deadline);
    const auto sl = static_cast<std::uint64_t>(slack.nanoseconds());
    return is_valid() ? InvokeSyscallFrame(op::kTimerArm, 0U, handle_.raw_value(), Lo32(dl),
                                           Hi32(dl), Lo32(sl), Hi32(sl))
                      : Status{StatusCode::InvalidHandle};
}
Status Timer::arm_periodic_at(Deadline initial_deadline, Duration period,
                              Duration slack) const noexcept
{
    const std::uint64_t dl = HookDeadlineNs(initial_deadline);
    const auto pd = static_cast<std::uint64_t>(period.nanoseconds());
    return !is_valid()
               ? Status{StatusCode::InvalidHandle}
               : ((period.nanoseconds() <= 0 || period.is_infinite())
                      ? Status{StatusCode::InvalidArgument}
                      : InvokeSyscallFrame(op::kTimerArm, 1U, handle_.raw_value(), Lo32(dl),
                                           Hi32(dl), Lo32(pd), Hi32(pd),
                                           static_cast<std::uintptr_t>(slack.nanoseconds())));
}
Status Timer::cancel() const noexcept
{
    return InvokeSyscallOnHandle(is_valid(), op::kTimerCancel, 0U, handle_.raw_value());
}
Expected<Duration> Timer::remaining() const noexcept
{
    const auto rem = InvokeSyscallU64(is_valid(), op::kTimerQuery, 0U, handle_.raw_value());
    return rem ? Expected<Duration>{Duration::from_nanoseconds(
                     static_cast<std::int64_t>(rem.value()))}
               : unexpected(rem.error());
}
Expected<TimerSnapshot> Timer::inspect_timer() const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    TimerSnapshot snap{};
    const Status st = InvokeSyscallFrame(op::kTimerQuery, 1U, handle_.raw_value(), HookPtr(&snap));
    return st.is_ok() ? Expected<TimerSnapshot>{snap} : unexpected(st);
}
Expected<std::uint64_t> Timer::wait_expiration(Deadline wait_deadline) const noexcept
{
    const std::uint64_t ns = HookDeadlineNs(wait_deadline);
    return InvokeSyscallU64(is_valid(), op::kTimerQuery, 2U, handle_.raw_value(), Lo32(ns),
                            Hi32(ns));
}
Expected<DynamicLibrary> DynamicLibrary::load(std::string_view library_name_or_path, LibraryVersion,
                                              LibraryCodePlacement) noexcept
{
    return unexpected(library_name_or_path.empty() ? Status{StatusCode::InvalidArgument}
                                                   : Status{StatusCode::NotSupported});
}
Expected<DynamicLibrary> DynamicLibrary::load_from_file(BorrowedHandle open_library_file,
                                                        LibraryVersion,
                                                        LibraryCodePlacement) noexcept
{
    return unexpected(Gate(open_library_file.is_valid()));
}
Expected<std::size_t>
DynamicLibrary::enumerate_loaded_libraries(std::span<LoadedLibraryInfo>) noexcept
{
    return unexpected(Status{StatusCode::NotSupported});
}
Expected<std::uintptr_t>
DynamicLibrary::resolve_symbol_by_name(std::string_view symbol_name) const noexcept
{
    return unexpected(!is_valid() ? Status{StatusCode::InvalidHandle}
                                  : (symbol_name.empty() ? Status{StatusCode::InvalidArgument}
                                                         : Status{StatusCode::NotSupported}));
}
Expected<std::uintptr_t>
DynamicLibrary::resolve_symbol_by_ordinal(std::uint32_t export_ordinal) const noexcept
{
    return unexpected(!is_valid() ? Status{StatusCode::InvalidHandle}
                                  : ((export_ordinal == 0U) ? Status{StatusCode::InvalidArgument}
                                                            : Status{StatusCode::NotSupported}));
}
Expected<LoadedLibraryInfo> DynamicLibrary::library_info() const noexcept
{
    return unexpected(Gate(is_valid()));
}
Status DynamicLibrary::unload_raw_library(RawHandleValue raw_handle) noexcept
{
    return Gate(raw_handle != kInvalidRawHandle);
}
GBX_WEAK_RUNTIME Expected<WaitSet> WaitSet::create() noexcept
{
    auto h = NewObj(op::kWaitSetCreate);
    return h ? Expected<WaitSet>{WaitSet{std::move(h.value())}} : unexpected(h.error());
}
GBX_WEAK_RUNTIME Status WaitSet::attach(BorrowedHandle target, std::uint64_t registration_key,
                                        SignalMask watched_signals,
                                        WaitTriggerMode trigger_mode) const noexcept
{
    return (is_valid() && target.is_valid())
               ? InvokeSyscallFrame(op::kWaitSetAdd, static_cast<std::uint32_t>(trigger_mode),
                                    handle_.raw_value(), target.raw_value(), Lo32(registration_key),
                                    Hi32(registration_key), watched_signals.bits())
               : Status{StatusCode::InvalidHandle};
}
GBX_WEAK_RUNTIME Status WaitSet::detach(BorrowedHandle target) const noexcept
{
    return InvokeSyscallOnHandle(is_valid() && target.is_valid(), op::kWaitSetRemove, 0U,
                                 handle_.raw_value(), target.raw_value());
}
GBX_WEAK_RUNTIME Status WaitSet::detach_by_key(std::uint64_t registration_key) const noexcept
{
    return InvokeSyscallOnHandle(is_valid(), op::kWaitSetRemove, 1U, handle_.raw_value(),
                                 Lo32(registration_key), Hi32(registration_key));
}
GBX_WEAK_RUNTIME Status WaitSet::post_pulse(std::uint64_t registration_key,
                                            std::uint16_t pulse_code,
                                            std::uint32_t pulse_value) const noexcept
{
    return is_valid() ? InvokeSyscallFrame(op::kWaitSetPostPulse, 0U, handle_.raw_value(),
                                           Lo32(registration_key), Hi32(registration_key),
                                           pulse_code, pulse_value)
                      : Status{StatusCode::InvalidHandle};
}
GBX_WEAK_RUNTIME Expected<std::size_t> WaitSet::wait(std::span<ReadyEvent> out_events,
                                                     Deadline deadline) const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    const std::uint64_t ns = HookDeadlineNs(deadline);
    std::uintptr_t count = 0U;
    const Status st =
        InvokeSyscallFrame(op::kWaitSetWait, 0U, handle_.raw_value(), HookPtr(out_events.data()),
                           out_events.size(), Lo32(ns), Hi32(ns), 0U, &count);
    return st.is_ok() ? Expected<std::size_t>{count} : unexpected(st);
}
coroutines::Task<Expected<ReadyEvent>> async_wait_handle_once(EventLoop&, BorrowedHandle target,
                                                              SignalMask, Deadline) noexcept
{
    co_return unexpected(Gate(target.is_valid()));
}
coroutines::Task<Expected<ReadyEvent>> async_wait_handle_once(BorrowedHandle target, SignalMask,
                                                              Deadline, EventLoop*) noexcept
{
    co_return unexpected(Gate(target.is_valid()));
}
coroutines::Task<Expected<ReadyEvent>> async_wait_handle_once(BorrowedHandle target, SignalMask,
                                                              Deadline,
                                                              coroutines::IAsyncExecutor*) noexcept
{
    co_return unexpected(Gate(target.is_valid()));
}
Status UserMutex::lock_contended_slow(std::uint32_t caller_token, Deadline deadline) noexcept
{
    const std::uint64_t ns = HookDeadlineNs(deadline);
    return InvokeSyscallFrame(op::kFutexWait, 0U, HookPtr(&state_), caller_token, Lo32(ns),
                              Hi32(ns));
}
void UserMutex::unlock_contended_slow(std::uint32_t caller_token) noexcept
{
    (void)InvokeSyscallFrame(op::kFutexWake, 0U, HookPtr(&state_), 1U, caller_token);
}
Status UserConditionVariable::wait_on_mutex(UserMutex& associated_mutex, Deadline deadline) noexcept
{
    const std::uint64_t ns = HookDeadlineNs(deadline);
    return InvokeSyscallFrame(op::kFutexWait, 1U, HookPtr(&sequence_), HookPtr(&associated_mutex),
                              Lo32(ns), Hi32(ns));
}
void UserConditionVariable::wake_waiters(std::uint32_t max_to_wake,
                                         UserMutex* requeue_target) noexcept
{
    (void)InvokeSyscallFrame((requeue_target != nullptr) ? op::kFutexRequeue : op::kFutexWake, 0U,
                             HookPtr(&sequence_), max_to_wake, HookPtr(requeue_target));
}
} // namespace gbx::api::system
