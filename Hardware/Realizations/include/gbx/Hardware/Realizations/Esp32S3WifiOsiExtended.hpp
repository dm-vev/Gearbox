/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiOsiExtended.hpp
 *
 * Extended zero-FreeRTOS Wi-Fi OSI primitives with blocking wait hooks and recursive mutexes.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiAdapter.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiPool.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiTable.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiPacketQueue.hpp"

namespace gbx::hardware::realizations
{

using WifiOsiTaskEntry = void (*)(void* arg) noexcept;

// Scheduler callbacks for Core-0 blocking semaphore/queue waits and per-task mutex ownership.
struct WifiOsiSchedulerHooks
{
    std::uint32_t (*currentTaskId)(void* context) noexcept {nullptr};
    bool (*yieldWaitTick)(void* context, std::uint32_t remainingTicks) noexcept {nullptr};
    void* context{nullptr};
    bool (*start)(void*, std::uint32_t, WifiOsiTaskEntry, void*, std::uint32_t,
                  std::uint32_t) noexcept {};
    bool (*stop)(void*, std::uint32_t) noexcept {};
    void (*delay)(void*, std::uint32_t) noexcept {};
    bool (*inIsr)() noexcept {};
    void (*requestYield)() noexcept {};
    bool (*wait)(void*, std::uint32_t, std::uint32_t) noexcept {};
    bool (*signal)(void*, std::uint32_t) noexcept {};
};

// Extended zero-RTOS Core-0 radio OSI runtime complementing Esp32S3WifiOsiAdapter:
//  1) Blocking semaphore/queue waits when blockTimeTicks > 0 (zero busy-spin)
//  2) Task-ID-keyed recursive mutexes with lockDepth tracking
//  3) Two-tier 32 KiB DRAM DMA + 128 KiB PSRAM control memory pool support
class Esp32S3WifiOsiExtended
{
public:
    static constexpr std::size_t kMaxRecursiveMutexes = 16U;
    static constexpr std::size_t kMaxRadioTasks = 4U;

    Esp32S3WifiOsiExtended(Esp32S3WifiOsiAdapter& baseAdapter,
                           Esp32S3CryptoAccel* cryptoAccel = nullptr,
                           WifiOsiSchedulerHooks schedHooks = {},
                           Esp32S3WifiOsiPool* pool = nullptr) noexcept;

    [[nodiscard]] Esp32S3WifiOsiAdapter& Base() noexcept { return m_base; }
    [[nodiscard]] const WifiOsiSchedulerHooks& Hooks() const noexcept { return m_schedHooks; }
    [[nodiscard]] bool InIsr() const noexcept { return m_schedHooks.inIsr && m_schedHooks.inIsr(); }
    bool Signal(std::uint32_t key) noexcept
    {
        return m_schedHooks.signal && m_schedHooks.signal(m_schedHooks.context, key);
    }
    [[nodiscard]] bool Wait(std::uint32_t key, std::uint32_t ticks) noexcept
    {
        return ticks && !InIsr() && m_schedHooks.wait &&
               m_schedHooks.wait(m_schedHooks.context, key, ticks);
    }
    struct DriverEvent
    {
        std::array<char, 24> base{};
        std::int32_t id{};
        std::size_t size{};
        std::array<std::uint8_t, 128> payload{};
    };
    [[nodiscard]] bool Post(const char* base, std::int32_t id, const void* data, std::size_t size,
                            std::uint32_t ticks) noexcept;
    [[nodiscard]] bool Pop(DriverEvent& event) noexcept;
    Esp32S3WifiPacketQueue& PacketQueue() noexcept { return m_packetQueue; }
    [[nodiscard]] std::uint32_t ActiveTaskId() const noexcept;
    [[nodiscard]] std::uint32_t WaitYieldCount() const noexcept { return m_waitYieldCount; }

    [[nodiscard]] foundation::Expected<void*> AllocateTiered(std::size_t sizeBytes,
                                                             bool dmaCapable) noexcept;
    [[nodiscard]] foundation::Expected<void*> ReallocateTiered(void* pointer,
                                                               std::size_t newSizeBytes) noexcept;
    [[nodiscard]] foundation::Status FreeTiered(void* pointer) noexcept;

    [[nodiscard]] foundation::Status TakeSemaphoreWait(std::uint32_t handle,
                                                       std::uint32_t blockTimeTicks) noexcept;
    [[nodiscard]] foundation::Status SendQueueWait(std::uint32_t handle,
                                                   std::span<const std::uint8_t> itemData,
                                                   std::uint32_t blockTimeTicks) noexcept;
    [[nodiscard]] foundation::Status ReceiveQueueWait(std::uint32_t handle,
                                                      std::span<std::uint8_t> outItemData,
                                                      std::uint32_t blockTimeTicks) noexcept;

    [[nodiscard]] foundation::Expected<std::uint32_t> CreateRecursiveMutex() noexcept;
    [[nodiscard]] foundation::Status DestroyRecursiveMutex(std::uint32_t handle) noexcept;
    [[nodiscard]] foundation::Status LockRecursiveMutex(std::uint32_t handle,
                                                        std::uint32_t ownerTaskId) noexcept;
    [[nodiscard]] foundation::Status LockRecursiveMutexWait(std::uint32_t handle,
                                                            std::uint32_t ownerTaskId) noexcept;
    [[nodiscard]] foundation::Status UnlockRecursiveMutex(std::uint32_t handle,
                                                          std::uint32_t ownerTaskId) noexcept;

    [[nodiscard]] foundation::Expected<std::uint32_t>
    CreateCore0Task(WifiOsiTaskEntry entry, void* arg, std::uint32_t coreId,
                    std::uint32_t stack = 4096U, std::uint32_t priority = 1U) noexcept;
    [[nodiscard]] foundation::Status DeleteCore0Task(std::uint32_t handle) noexcept;
    [[nodiscard]] std::uint32_t ActiveTaskCount() const noexcept { return m_activeTasks; }

    [[nodiscard]] foundation::Expected<std::uint32_t> WaitEventBits(std::uint32_t handle,
                                                                    std::uint32_t waitMask,
                                                                    bool clearOnExit,
                                                                    bool waitAll) noexcept;

    [[nodiscard]] std::uint32_t NextRandomU32() noexcept;
    void DelayUs(std::uint32_t microseconds) noexcept;
    [[nodiscard]] std::uint64_t TotalDelayUs() const noexcept { return m_totalDelayUs; }

private:
    struct RecursiveMutexSlot
    {
        std::uint32_t ownerTaskId{Esp32S3WifiOsiAdapter::kInvalidHandle};
        std::uint32_t lockDepth{0U};
        bool active{false};
    };

    struct RadioTaskSlot
    {
        WifiOsiTaskEntry entry{nullptr};
        void* arg{nullptr};
        bool active{false};
    };

    Esp32S3WifiOsiAdapter& m_base;
    Esp32S3CryptoAccel* m_crypto{nullptr};
    WifiOsiSchedulerHooks m_schedHooks{};
    Esp32S3WifiPacketQueue m_packetQueue{};
    Esp32S3WifiOsiPool* m_pool{nullptr};
    std::array<RecursiveMutexSlot, kMaxRecursiveMutexes> m_recMutexes{};
    std::array<DriverEvent, 4> m_events{};
    std::size_t m_eventHead{}, m_eventCount{};
    std::array<RadioTaskSlot, kMaxRadioTasks> m_tasks{};
    std::uint32_t m_activeTasks{0U};
    std::uint32_t m_waitYieldCount{0U};
    std::uint32_t m_fallbackRng{0xA5A55A5AU};
    std::uint64_t m_totalDelayUs{0ULL};
};

// Complete C-compatible trampoline table extending GbxWifiOsiFuncsTable for ESP32-S3
// Wi-Fi radio blobs without any external RTOS symbols.
struct GbxWifiOsiExtendedTable
{
    const GbxWifiOsiFuncsTable* base;
    void* (*mallocDma)(std::size_t sizeBytes) noexcept;
    void* (*mallocControl)(std::size_t sizeBytes) noexcept;
    void (*freeAny)(void* pointer) noexcept;
    std::int32_t (*semphrTakeBlocking)(void* semaphore, std::uint32_t blockTimeTicks) noexcept;
    void (*semphrDelete)(void* semaphore) noexcept;
    void (*queueDelete)(void* queue) noexcept;
    std::int32_t (*timerDisarm)(void* timer) noexcept;
    void (*timerDelete)(void* timer) noexcept;
    void* (*recursiveMutexCreate)() noexcept;
    void (*recursiveMutexDelete)(void* mutex) noexcept;
    std::int32_t (*recursiveMutexLock)(void* mutex) noexcept;
    std::int32_t (*recursiveMutexUnlock)(void* mutex) noexcept;
    void* (*eventGroupCreate)() noexcept;
    void (*eventGroupDelete)(void* group) noexcept;
    std::uint32_t (*eventGroupSetBits)(void* group, std::uint32_t bits) noexcept;
    std::uint32_t (*eventGroupClearBits)(void* group, std::uint32_t bits) noexcept;
    std::uint32_t (*eventGroupWaitBits)(void* group, std::uint32_t bits, bool clearOnExit,
                                        bool waitAll) noexcept;
    void* (*taskCreatePinnedToCore0)(WifiOsiTaskEntry entry, void* arg,
                                     std::uint32_t coreId) noexcept;
    void (*taskDelete)(void* task) noexcept;
    std::uint32_t (*getRandom)() noexcept;
    void (*delayUs)(std::uint32_t microseconds) noexcept;
};

void BindWifiOsiExtended(Esp32S3WifiOsiExtended* extended) noexcept;
[[nodiscard]] const GbxWifiOsiExtendedTable* GetWifiOsiExtendedTable() noexcept;

} // namespace gbx::hardware::realizations
