/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestKernelScheduler.cpp
 *
 * Unit tests for preemptive priority scheduling, sleep queues, and tick accounting.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>

#include "gbx/Coroutines/ActorMailbox.hpp"
#include "gbx/Coroutines/CancellationToken.hpp"
#include "gbx/Kernel/ProcessManagement/DualCoreScheduler.hpp"
#include "gbx/Kernel/ProcessManagement/PriorityInheritanceLock.hpp"
#include "gbx/Kernel/ProcessManagement/RunQueue.hpp"
#include "gbx/Kernel/ProcessManagement/TicklessTimerQueue.hpp"

namespace
{

using gbx::coroutines::ActorMailbox;
using gbx::coroutines::CancellationToken;
using gbx::foundation::Deadline;
using gbx::foundation::Duration;
using gbx::foundation::MonotonicTime;
using gbx::foundation::StatusCode;
using gbx::kernel::process::DualCoreScheduler;
using gbx::kernel::process::ExpiredTimer;
using gbx::kernel::process::PriorityInheritanceLock;
using gbx::kernel::process::RunQueue;
using gbx::kernel::process::TicklessTimerQueue;

int Fail(const char* message) noexcept
{
    (void)std::fputs(message, stderr);
    (void)std::fputc('\n', stderr);
    return 1;
}

struct MoveOnlyPayload
{
    static inline int s_liveCount = 0;
    std::uint32_t value{0U};

    explicit MoveOnlyPayload(std::uint32_t v) noexcept
        : value(v)
    {
        ++s_liveCount;
    }
    MoveOnlyPayload(const MoveOnlyPayload&) = delete;
    MoveOnlyPayload& operator=(const MoveOnlyPayload&) = delete;
    MoveOnlyPayload(MoveOnlyPayload&& other) noexcept
        : value(other.value)
    {
        other.value = 0U;
        ++s_liveCount;
    }
    MoveOnlyPayload& operator=(MoveOnlyPayload&& other) noexcept
    {
        if (this != &other)
        {
            value = other.value;
            other.value = 0U;
        }
        return *this;
    }
    ~MoveOnlyPayload() noexcept { --s_liveCount; }
};

bool TestCancellationToken() noexcept
{
    CancellationToken root{};
    CancellationToken childA{};
    CancellationToken childB{};
    CancellationToken grandChild{};

    if (!root.AttachChild(childA).is_ok() || !root.AttachChild(childB).is_ok() ||
        !childA.AttachChild(grandChild).is_ok())
    {
        return false;
    }
    if (root.AttachChild(root).code() != StatusCode::InvalidArgument ||
        grandChild.AttachChild(root).code() != StatusCode::InvalidArgument ||
        root.ChildCount() != 2U)
    {
        return false;
    }
    if (!root.RequestCancel().is_ok() || !root.IsCanceled() || !childA.IsCanceled() ||
        !childB.IsCanceled() || !grandChild.IsCanceled())
    {
        return false;
    }

    CancellationToken lateChild{};
    if (!root.AttachChild(lateChild).is_ok() || !lateChild.IsCanceled())
    {
        return false;
    }
    if (!root.DetachChild(lateChild).is_ok() || lateChild.HasParent())
    {
        return false;
    }
    root.Reset();
    return !root.IsCanceled();
}

bool TestActorMailbox() noexcept
{
    MoveOnlyPayload::s_liveCount = 0;
    {
        ActorMailbox<MoveOnlyPayload, 3U> mailbox{};
        if (!mailbox.IsEmpty() || mailbox.TryReceive().error().code() != StatusCode::QueueEmpty)
        {
            return false;
        }
        if (!mailbox.TrySend(MoveOnlyPayload{10U}).is_ok() ||
            !mailbox.TrySend(MoveOnlyPayload{20U}).is_ok() ||
            !mailbox.TrySend(MoveOnlyPayload{30U}).is_ok())
        {
            return false;
        }
        if (!mailbox.IsFull() || mailbox.HighWaterMark() != 3U ||
            mailbox.TrySend(MoveOnlyPayload{40U}).code() != StatusCode::QueueFull ||
            mailbox.DroppedCount() != 1U)
        {
            return false;
        }

        mailbox.Close();
        if (mailbox.TrySend(MoveOnlyPayload{50U}).code() != StatusCode::PeerClosed)
        {
            return false;
        }

        const auto first = mailbox.TryReceive();
        const auto second = mailbox.TryReceive();
        const auto third = mailbox.TryReceive();
        const auto fourth = mailbox.TryReceive();
        if (!first.has_value() || first.value().value != 10U || !second.has_value() ||
            second.value().value != 20U || !third.has_value() || third.value().value != 30U ||
            fourth.has_value() || fourth.error().code() != StatusCode::PeerClosed)
        {
            return false;
        }
    }
    return MoveOnlyPayload::s_liveCount == 0;
}

bool TestRunQueue() noexcept
{
    RunQueue rtQueue(GBX_CORE_0_REALTIME);
    if (rtQueue.Enqueue(1U, 10U, GBX_CORE_1_GENERAL).code() != StatusCode::AccessDenied)
    {
        return false;
    }
    if (!rtQueue.Enqueue(1U, 10U, GBX_CORE_0_REALTIME).is_ok() ||
        !rtQueue.Enqueue(2U, 20U, GBX_CORE_0_REALTIME).is_ok() ||
        !rtQueue.Enqueue(3U, 20U, GBX_CORE_ANY).is_ok() ||
        rtQueue.Enqueue(2U, 20U, GBX_CORE_0_REALTIME).code() != StatusCode::AlreadyExists)
    {
        return false;
    }
    if (rtQueue.HighestPriority() != 20U || rtQueue.Size() != 3U)
    {
        return false;
    }
    if (!rtQueue.Reprioritize(1U, 25U).is_ok() || rtQueue.HighestPriority() != 25U)
    {
        return false;
    }
    const auto p0 = rtQueue.DequeueHighest();
    const auto p1 = rtQueue.DequeueHighest();
    const auto p2 = rtQueue.DequeueHighest();
    return p0.has_value() && p0.value() == 1U && p1.has_value() && p1.value() == 2U &&
           p2.has_value() && p2.value() == 3U && rtQueue.IsEmpty();
}

bool TestTicklessTimerQueue() noexcept
{
    TicklessTimerQueue timers{};
    const MonotonicTime t0{0U};
    const auto oneShot =
        timers.ScheduleOneShot(1U, Deadline::after(t0, Duration::from_milliseconds(15)), false);
    const auto wakeTimer =
        timers.SchedulePeriodic(2U, Deadline::after(t0, Duration::from_milliseconds(20)),
                                Duration::from_milliseconds(10), true);
    const auto cancelled =
        timers.ScheduleOneShot(3U, Deadline::after(t0, Duration::from_milliseconds(5)), false);
    if (!oneShot.has_value() || !wakeTimer.has_value() || !cancelled.has_value())
    {
        return false;
    }
    if (!timers.Cancel(cancelled.value()).is_ok())
    {
        return false;
    }
    if (timers.TicklessDelta(t0, false).milliseconds() != 15 ||
        timers.TicklessDelta(t0, true).milliseconds() != 20)
    {
        return false;
    }

    std::array<ExpiredTimer, 2U> out{};
    const std::size_t fired = timers.Advance(t0 + Duration::from_milliseconds(45), out);
    if (fired != 2U || out[0].timerId != oneShot.value() || out[1].timerId != wakeTimer.value() ||
        out[1].overruns != 2U)
    {
        return false;
    }
    return timers.ActiveCount() == 1U &&
           timers.NextDeadline(true).absolute_nanoseconds() == 50'000'000ULL;
}

bool TestPriorityInheritance() noexcept
{
    PriorityInheritanceLock pi{};
    if (!pi.RegisterTask(0U, 5U).is_ok() || !pi.RegisterTask(1U, 10U).is_ok() ||
        !pi.RegisterTask(2U, 25U).is_ok())
    {
        return false;
    }
    const auto lockA = pi.CreateLock();
    const auto lockB = pi.CreateLock();
    if (!lockA.has_value() || !lockB.has_value())
    {
        return false;
    }
    if (!pi.Acquire(lockA.value(), 0U).is_ok() || !pi.Acquire(lockB.value(), 1U).is_ok())
    {
        return false;
    }
    if (pi.Acquire(lockA.value(), 0U).code() != StatusCode::DeadlockDetected)
    {
        return false;
    }
    if (pi.Acquire(lockA.value(), 1U).code() != StatusCode::WouldBlock ||
        pi.Acquire(lockB.value(), 2U).code() != StatusCode::WouldBlock)
    {
        return false;
    }
    if (pi.EffectivePriority(1U) != 25U || pi.EffectivePriority(0U) != 25U)
    {
        return false;
    }

    const auto wokenA = pi.Release(lockA.value(), 0U);
    if (!wokenA.has_value() || wokenA.value() != 1U || pi.EffectivePriority(0U) != 5U ||
        pi.EffectivePriority(1U) != 25U)
    {
        return false;
    }

    const auto wokenB = pi.Release(lockB.value(), 1U);
    if (!wokenB.has_value() || wokenB.value() != 2U || pi.EffectivePriority(1U) != 10U)
    {
        return false;
    }
    // Task 1 now holds lockA (not waiting); task 2 holds lockB.
    // Task 2 waiting on lockA blocks cleanly and boosts task 1; then task 1 acquiring lockB
    // closes the A-B / B-A cycle and triggers DeadlockDetected.
    if (pi.Acquire(lockA.value(), 2U).code() != StatusCode::WouldBlock ||
        pi.EffectivePriority(1U) != 25U)
    {
        return false;
    }
    return pi.Acquire(lockB.value(), 1U).code() == StatusCode::DeadlockDetected;
}

bool TestInheritanceDepthGuard() noexcept
{
    PriorityInheritanceLock pi{};
    constexpr std::uint16_t kChain =
        static_cast<std::uint16_t>(PriorityInheritanceLock::kMaxInheritanceDepth + 2U);
    std::array<std::uint16_t, kChain> locks{};
    for (std::uint16_t idx = 0U; idx < kChain; ++idx)
    {
        if (!pi.RegisterTask(idx, static_cast<std::uint8_t>(idx + 1U)).is_ok())
        {
            return false;
        }
        const auto lockRes = pi.CreateLock();
        if (!lockRes.has_value())
        {
            return false;
        }
        locks[idx] = lockRes.value();
        if (!pi.Acquire(locks[idx], idx).is_ok())
        {
            return false;
        }
    }
    for (std::uint16_t idx = 1U; idx < kChain - 1U; ++idx)
    {
        if (pi.Acquire(locks[idx - 1U], idx).code() != StatusCode::WouldBlock)
        {
            return false;
        }
    }
    return pi.Acquire(locks[kChain - 2U], kChain - 1U).code() ==
           StatusCode::InheritanceDepthExceeded;
}

bool TestDualCoreScheduler() noexcept
{
    DualCoreScheduler sched{};
    const MonotonicTime t0{0U};
    const auto rtTask = sched.CreateTask(GBX_PRIORITY_HARD_REALTIME, GBX_CORE_0_REALTIME);
    const auto appLow =
        sched.CreateTask(GBX_PRIORITY_NORMAL, GBX_CORE_1_GENERAL, Duration::from_milliseconds(10));
    const auto appPeer =
        sched.CreateTask(GBX_PRIORITY_NORMAL, GBX_CORE_ANY, Duration::from_milliseconds(10));
    const auto appHigh = sched.CreateTask(GBX_PRIORITY_INTERACTIVE, GBX_CORE_1_GENERAL,
                                          Duration::from_milliseconds(10));
    if (!rtTask.has_value() || !appLow.has_value() || !appPeer.has_value() || !appHigh.has_value())
    {
        return false;
    }

    if (!sched.EnqueueTask(rtTask.value(), t0).is_ok() ||
        !sched.EnqueueTask(appLow.value(), t0).is_ok() ||
        !sched.EnqueueTask(appPeer.value(), t0).is_ok())
    {
        return false;
    }
    if (sched.RunningTask(DualCoreScheduler::kCoreRealtime) != rtTask.value() ||
        sched.RunningTask(DualCoreScheduler::kCoreGeneral) != appLow.value())
    {
        return false;
    }

    // Preemption at t = 4 ms on Core 1 does not disturb Core 0.
    const MonotonicTime t4 = t0 + Duration::from_milliseconds(4);
    if (!sched.EnqueueTask(appHigh.value(), t4).is_ok())
    {
        return false;
    }
    if (sched.RunningTask(DualCoreScheduler::kCoreGeneral) != appHigh.value() ||
        sched.RunningTask(DualCoreScheduler::kCoreRealtime) != rtTask.value() ||
        sched.Preemptions(DualCoreScheduler::kCoreGeneral) != 1U ||
        sched.TaskCpuTime(appLow.value()).milliseconds() != 4)
    {
        return false;
    }

    // Put high-priority task to sleep until t = 25 ms; round-robin rotates equal peers.
    if (!sched
             .SleepUntil(appHigh.value(), Deadline::after(t0, Duration::from_milliseconds(25)), t4,
                         true)
             .is_ok())
    {
        return false;
    }
    if (sched.RunningTask(DualCoreScheduler::kCoreGeneral) != appLow.value())
    {
        return false;
    }
    const auto nextAfter10 = sched.AdvanceTo(t0 + Duration::from_milliseconds(10));
    if (sched.RunningTask(DualCoreScheduler::kCoreGeneral) != appPeer.value() ||
        nextAfter10.absolute_nanoseconds() != 25'000'000ULL)
    {
        return false;
    }
    const auto nextAfter25 = sched.AdvanceTo(t0 + Duration::from_milliseconds(25));
    if (sched.RunningTask(DualCoreScheduler::kCoreGeneral) != appHigh.value() ||
        !nextAfter25.is_infinite())
    {
        return false;
    }

    // Suspend all tasks and verify tickless low-power sleep entry.
    if (!sched.TerminateTask(rtTask.value()).is_ok() ||
        !sched.TerminateTask(appLow.value()).is_ok() ||
        !sched.TerminateTask(appPeer.value()).is_ok() ||
        !sched
             .SleepUntil(appHigh.value(), Deadline::after(t0, Duration::from_milliseconds(100)),
                         t0 + Duration::from_milliseconds(25), true)
             .is_ok())
    {
        return false;
    }
    return sched.CanEnterLowPowerSleep() &&
           sched.IdleTicklessDelta(t0 + Duration::from_milliseconds(25), true).milliseconds() == 75;
}

} // namespace

int main()
{
    if (!TestCancellationToken())
    {
        return Fail("TestKernelScheduler: CancellationToken failed");
    }
    if (!TestActorMailbox())
    {
        return Fail("TestKernelScheduler: ActorMailbox failed");
    }
    if (!TestRunQueue())
    {
        return Fail("TestKernelScheduler: RunQueue failed");
    }
    if (!TestTicklessTimerQueue())
    {
        return Fail("TestKernelScheduler: TicklessTimerQueue failed");
    }
    if (!TestPriorityInheritance())
    {
        return Fail("TestKernelScheduler: PriorityInheritanceLock failed");
    }
    if (!TestInheritanceDepthGuard())
    {
        return Fail("TestKernelScheduler: Inheritance depth guard failed");
    }
    if (!TestDualCoreScheduler())
    {
        return Fail("TestKernelScheduler: DualCoreScheduler failed");
    }
    (void)std::puts("TestKernelScheduler: PASS");
    return 0;
}
