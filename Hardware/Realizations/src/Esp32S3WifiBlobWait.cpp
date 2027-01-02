/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   Esp32S3WifiBlobWait.cpp
 */

#include "Esp32S3WifiBlobOsiV9Internal.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"

namespace gbx::hardware::realizations::blob_osi_detail
{
namespace
{
using Sync = foundation::PlatformSyncHooks;
std::array<foundation::SpinLock, 4> g_locks{};
std::atomic<std::uint32_t> g_used{0};
template <typename Operation> bool Retry(std::uint32_t key, std::uint32_t ticks, Operation op)
{
    auto* osi = GetBoundWifiBlobOsi();
    if (!osi)
        return false;
    const auto start = osi->Base().MonotonicTimeUs();
    // A synchronous request from the foreground may need a worker to run
    // before the main loop resumes. Bound even an infinite driver timeout.
    std::uint32_t yields = 0U;
    constexpr std::uint32_t kMaxForegroundYields = 256U;
    for (;;)
    {
        // Core 0 owns these objects. Mask IRQs across predicate and wait registration.
        auto ps = Sync::disable_local_interrupts();
        auto status = op(*osi);
        const auto elapsed = (osi->Base().MonotonicTimeUs() - start) / 1000U;
        const auto left = ticks == UINT32_MAX ? ticks
                          : elapsed >= ticks  ? 0U
                                              : ticks - static_cast<std::uint32_t>(elapsed);
        const bool blocked = status == foundation::StatusCode::WouldBlock ||
                             status == foundation::StatusCode::QueueFull ||
                             status == foundation::StatusCode::QueueEmpty ||
                             status == foundation::StatusCode::Busy;
        const bool parked = blocked && osi->Wait(key, left);
        Sync::restore_local_interrupts(ps);
        if (parked)
            continue;
        const auto& hooks = osi->Hooks();
        if (!blocked || !left || !hooks.yieldWaitTick || osi->InIsr() ||
            yields >= kMaxForegroundYields || yields >= ticks ||
            !hooks.yieldWaitTick(hooks.context, left))
            return status == foundation::StatusCode::Ok;
        ++yields;
    }
}

// The packet mailbox lives outside the adapter's numbered queues. Give its
// readers and writers distinct wait keys immediately after the last slot.
std::int32_t TransferPacket(void* queue, void* item, std::uint32_t ticks, bool send, bool front,
                            void* woken)
{
    constexpr std::uint32_t writers = 0x200U + Esp32S3WifiOsiAdapter::kMaxQueues;
    constexpr std::uint32_t readers = 0x300U + Esp32S3WifiOsiAdapter::kMaxQueues;
    if (!item || !Retry(send ? writers : readers, ticks,
                        [=](auto& osi)
                        {
                            auto& mailbox = osi.PacketQueue();
                            if (!mailbox.Owns(queue))
                                return foundation::StatusCode::InvalidHandle;
                            return mailbox.Transfer(osi.Base(), item, send, front)
                                       ? foundation::StatusCode::Ok
                                       : foundation::StatusCode::WouldBlock;
                        }))
        return 0;
    if (GetBoundWifiBlobOsi()->Signal(send ? readers : writers) && woken)
        *static_cast<std::int32_t*>(woken) = 1;
    return 1;
}
} // namespace

void* BlobSpinLockCreate()
{
    for (std::uint32_t i = 0; i < g_locks.size(); ++i)
        if ((g_used.fetch_or(1U << i) & (1U << i)) == 0)
            return &g_locks[i];
    return nullptr;
}
void BlobSpinLockDelete(void* lock)
{
    for (std::uint32_t i = 0; i < g_locks.size(); ++i)
        if (lock == &g_locks[i])
            g_used.fetch_and(~(1U << i));
}
std::uint32_t BlobWifiIntDisable(void* lock)
{
    auto ps = Sync::disable_local_interrupts();
    if (lock)
        static_cast<foundation::SpinLock*>(lock)->lock();
    return ps;
}
void BlobWifiIntRestore(void* lock, std::uint32_t ps)
{
    if (lock)
        static_cast<foundation::SpinLock*>(lock)->unlock();
    Sync::restore_local_interrupts(ps);
}
std::int32_t BlobSemphrTake(void* sem, std::uint32_t ticks)
{
    auto h = DecodeHandle(sem);
    return Retry(0x100U + h, ticks, [h](auto& osi) { return osi.Base().TakeSemaphore(h).code(); });
}
std::int32_t BlobSemphrGive(void* sem)
{
    auto* osi = GetBoundWifiBlobOsi();
    auto h = DecodeHandle(sem);
    if (!osi || !osi->Base().GiveSemaphore(h).is_ok())
        return 0;
    osi->Signal(0x100U + h);
    return 1;
}

static std::int32_t Send(void* queue, void* item, std::uint32_t ticks, bool front, void* woken)
{
    if (woken)
        *static_cast<std::int32_t*>(woken) = 0;
    if (auto* osi = GetBoundWifiBlobOsi(); osi && osi->PacketQueue().Owns(queue))
        return TransferPacket(queue, item, ticks, true, front, woken);
    const auto h = DecodeHandle(queue);
    auto len = QueueItemSize(h);
    if (!item || !len)
        return 0;
    if (!Retry(0x200U + h, ticks,
               [=](auto& osi) {
                   return osi.Base()
                       .SendQueue(h, {static_cast<const std::uint8_t*>(item), len}, front)
                       .code();
               }))
        return 0;
    if (GetBoundWifiBlobOsi()->Signal(0x300U + h) && woken)
        *static_cast<std::int32_t*>(woken) = 1;
    return 1;
}
std::int32_t BlobQueueSend(void* q, void* item, std::uint32_t ticks)
{
    return Send(q, item, ticks, false, nullptr);
}
std::int32_t BlobQueueFront(void* q, void* item, std::uint32_t ticks)
{
    return Send(q, item, ticks, true, nullptr);
}
std::int32_t BlobQueueSendFromIsr(void* q, void* item, void* woken)
{
    return Send(q, item, 0U, false, woken);
}
std::int32_t BlobQueueRecv(void* q, void* item, std::uint32_t ticks)
{
    if (auto* osi = GetBoundWifiBlobOsi(); osi && osi->PacketQueue().Owns(q))
        return TransferPacket(q, item, ticks, false, false, nullptr);
    const auto h = DecodeHandle(q);
    const auto len = QueueItemSize(h);
    if (!item || !len ||
        !Retry(
            0x300U + h, ticks, [=](auto& osi)
            { return osi.Base().ReceiveQueue(h, {static_cast<std::uint8_t*>(item), len}).code(); }))
        return 0;
    GetBoundWifiBlobOsi()->Signal(0x200U + h);
    return 1;
}

std::uint32_t BlobEventGroupSetBits(void* eg, std::uint32_t bits)
{
    auto* osi = GetBoundWifiBlobOsi();
    const auto h = DecodeHandle(eg);
    if (!osi)
        return 0;
    auto ps = osi->Base().EnterCritical();
    (void)osi->Base().SetEventBits(h, bits);
    const auto cur = osi->Base().ReadEventBits(h);
    osi->Base().ExitCritical(ps);
    osi->Signal(0x400U + h);
    return cur.has_value() ? *cur : 0U;
}
std::uint32_t BlobEventGroupClearBits(void* eg, std::uint32_t bits)
{
    auto* osi = GetBoundWifiBlobOsi();
    if (!osi)
        return 0;
    auto ps = osi->Base().EnterCritical();
    const auto h = DecodeHandle(eg);
    const auto cur = osi->Base().ReadEventBits(h);
    (void)osi->Base().ClearEventBits(h, bits);
    osi->Base().ExitCritical(ps);
    return cur.has_value() ? *cur : 0U;
}
std::uint32_t BlobEventGroupWaitBits(void* eg, std::uint32_t mask, int clear, int all,
                                     std::uint32_t ticks)
{
    auto h = DecodeHandle(eg);
    std::uint32_t result = 0;
    (void)Retry(0x400U + h, ticks,
                [&](auto& osi)
                {
                    auto cur = osi.WaitEventBits(h, mask, clear != 0, all != 0);
                    if (cur.has_value())
                    {
                        result = *cur;
                        return foundation::StatusCode::Ok;
                    }
                    auto bits = osi.Base().ReadEventBits(h);
                    if (bits.has_value())
                        result = *bits;
                    return cur.error().code();
                });
    return result;
}
} // namespace gbx::hardware::realizations::blob_osi_detail
