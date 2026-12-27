/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckKernelRuntime.hpp
 *
 * Internal-DRAM dual-core kernel runtime integrating Xtensa `VECBASE`,
 * `Esp32S3InterruptTimerRuntime`, `DualCoreScheduler`, `DualCoreRuntime`,
 * `DualCoreWatchdog` (`TIMG0` / `TIMG1`), `MinidumpWriter`, `PubSubBroker`,
 * `RpcChannelBroker`, `WorldCallGate`, `ArenaManager`, and `PsramPoolManager`
 * anchored strictly at `0x3C900000` (7.0 MiB — never overlapping the 1.0 MiB
 * system workspace at `0x3C800000`).
 *
 * Invariants:
 *   - All kernel state, stacks, and minidump scratch live in internal DRAM.
 *   - Core 1 boots via `.iram0.text` `gbx_core1_boot_trampoline` (never raw C++).
 *   - `PsramPoolManager` NEVER calls `InitializeHardwareWindow()`.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckPsramWorkspace.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"
#include "gbx/Kernel/Architecture/Realizations/EspressifEsp32S3/Esp32S3InterruptTimerRuntime.hpp"
#include "gbx/Kernel/Core/DualCoreWatchdog.hpp"
#include "gbx/Kernel/Core/MinidumpWriter.hpp"
#include "gbx/Kernel/Core/WorldCallGate.hpp"
// clang-format off
#include "gbx/Kernel/Messaging/PubSubBroker.hpp"
#include "gbx/Kernel/Messaging/RpcChannelBroker.hpp"
#include "gbx/Kernel/MemoryManagement/ArenaManager.hpp"
#include "gbx/Kernel/MemoryManagement/PsramPoolManager.hpp"
// clang-format on
#include "gbx/Kernel/ProcessManagement/DualCoreRuntime.hpp"
#include "gbx/Kernel/ProcessManagement/DualCoreScheduler.hpp"

extern "C"
{
    /// @brief Core 1 kernel stack top read by `TDeckCore1Trampoline.S` before `call4`.
    extern volatile std::uintptr_t g_core1BootStackTop;
    /// @brief Naked `.iram0.text` APP_CPU (Core 1) boot trampoline.
    void gbx_core1_boot_trampoline(void) noexcept;
    /// @brief C++ Core 1 kernel entrypoint invoked via `call4` from the trampoline.
    void Core1KernelMain(void) noexcept;
}

namespace gbx::system_image
{

/// @brief Dedicated 32 KiB internal-DRAM stacks (`Core0Isr 8K + Core1 16K + Core1Isr 8K`).
///
/// Core 0 kernel execution uses the top 32 KiB of internal DRAM (`0x3FCD0000..0x3FCD8000`)
/// protected by the `_bss_end <= _core0_stack_bottom` linker assertion.
struct alignas(16) KernelSecondaryStacks
{
    alignas(
        16) std::array<std::uint8_t, kernel::process::kCore1KernelStackBytes * 2U> m_core1Kernel{};
    alignas(16) std::array<std::uint8_t, kernel::process::kCore0IsrStackBytes> m_core0Isr{};
    alignas(16) std::array<std::uint8_t, kernel::process::kCore1IsrStackBytes> m_core1Isr{};

    /// @brief Builds the `DualCoreStackLayout` descriptor for `DualCoreRuntime`.
    [[nodiscard]] kernel::process::DualCoreStackLayout Layout() const noexcept;
};

static_assert(sizeof(KernelSecondaryStacks) == 32U * 1024U,
              "Secondary kernel stacks must occupy exactly 32 KiB internal DRAM");

/// @brief Optional injectable configuration for booting `TDeckKernelRuntime` (host or hardware).
struct KernelRuntimeConfig
{
    std::uint8_t* psramAppBaseOverride{nullptr}; ///< Host fallback app arena buffer (optional).
    std::size_t psramAppBytesOverride{0U};       ///< Host fallback app arena size in bytes.
    SystemPsramWorkspace* psramWorkspace{
        nullptr}; ///< Non-null PSRAM workspace for software brokers.
    std::uint32_t watchdogTimeoutMs{kernel::core::DualCoreWatchdog::kDefaultTimeoutMs};
    std::uint64_t bootNowMs{0ULL};
    bool launchHardwareCore1{true}; ///< True on ESP32-S3; host tests may step Core 1 manually.
    kernel::core::MinidumpStorageHooks minidumpHooks{};
};

/// @brief Portable snapshot of live kernel runtime health metrics.
struct KernelRuntimeStatus
{
    bool booted{false};
    bool vecbaseInstalled{false};
    bool interruptsRouted{false};
    bool psramPoolReady{false};
    bool core1Booted{false};
    bool core1Running{false};
    bool watchdogsArmed{false};
    std::uint32_t watchdogTrips{0U};
    std::size_t psramTotalPages{0U};
    std::size_t psramFreePages{0U};
};

/// @brief World0 dual-core kernel runtime container living in internal DRAM.
class TDeckKernelRuntime
{
public:
    TDeckKernelRuntime() noexcept;
    ~TDeckKernelRuntime() noexcept;
    TDeckKernelRuntime(const TDeckKernelRuntime&) = delete;
    TDeckKernelRuntime& operator=(const TDeckKernelRuntime&) = delete;

    /// @brief Returns the active global runtime instance accessed by `Core1KernelMain()`.
    [[nodiscard]] static TDeckKernelRuntime* Active() noexcept;

    /// @brief Installs `VECBASE`, routes IRQs, initializes app PSRAM pool (`0x3C900000`, 7 MiB),
    ///        boots Core 1 via `gbx_core1_boot_trampoline`, and arms `TIMG0`/`TIMG1` WDTs.
    [[nodiscard]] foundation::Status Boot(const KernelRuntimeConfig& config) noexcept;

    /// @brief Binds storage callbacks used by `MinidumpWriter` for Tier-1/Tier-2 crash dumps.
    void AttachMinidumpHooks(const kernel::core::MinidumpStorageHooks& hooks) noexcept;

    /// @brief Builds `FlashCoreParkHooks` parking Core 1 in IRAM across SPI1 flash ops.
    [[nodiscard]] hardware::realizations::FlashCoreParkHooks MakeFlashCoreParkHooks() noexcept;

    /// @brief Feeds Core 0 hardware and software watchdog heartbeat deadlines.
    [[nodiscard]] foundation::Status FeedCore0Watchdog(std::uint64_t nowMs) noexcept;

    /// @brief Feeds Core 1 hardware and software watchdog heartbeat deadlines.
    [[nodiscard]] foundation::Status FeedCore1Watchdog(std::uint64_t nowMs) noexcept;

    /// @brief Checks both cores' watchdog heartbeats and returns error if either stalled.
    [[nodiscard]] foundation::Status CheckWatchdogs(std::uint64_t nowMs) noexcept;

    /// @brief Contains a World1 fault, writes a CRC-32 sealed minidump, and tears down its arena.
    [[nodiscard]] foundation::Expected<kernel::core::MinidumpWriteResult>
    HandleWorld1Fault(const kernel::core::FaultRecord& fault, std::string_view processName,
                      std::span<std::uint8_t> minidumpScratch) noexcept;

    /// @brief Harvests any pending World0 panic record from `RTC_SLOW_MEM` / `0x01F000`.
    [[nodiscard]] foundation::Expected<kernel::core::MinidumpWriteResult>
    HarvestPendingPanic() noexcept;

    /// @brief Callback invoked on Core 1 during every scheduler iteration.
    using Core1WorkFn = void (*)(std::uint64_t nowMs, void* ctx) noexcept;
    using WifiTaskEntryFn = void (*)(void* arg) noexcept;

    /// @brief Registers background work executed by Core 1 on every tick.
    void SetCore1WorkCallback(Core1WorkFn fn, void* ctx) noexcept
    {
        m_core1WorkCtx = ctx;
        m_core1WorkFn = fn;
    }

    /// @brief Publishes a radio task (e.g. Espressif `ppTask`) to execute on Core 1.
    void LaunchCore1WifiTask(WifiTaskEntryFn entry, void* arg, std::uint32_t taskId) noexcept
    {
        m_core1WifiTaskArg = arg;
        m_core1WifiTaskId = taskId;
        __atomic_store_n(&m_core1WifiTaskEntry, entry, __ATOMIC_RELEASE);
    }
    [[nodiscard]] std::uint32_t Core1WifiTaskId() const noexcept { return m_core1WifiTaskId; }
    void ServiceCore1RadioYield(std::uint64_t nowMs) noexcept;

    /// @brief Parks Core 1 in internal IRAM with zero PSRAM/Flash access before Light Sleep.
    [[nodiscard]] foundation::Status ParkCore1ForSleep(std::uint32_t maxSpins = 200000U) noexcept
    {
#if defined(__XTENSA__)
        if (!m_dualCore.IsCore1Running())
        {
            return foundation::Status::ok();
        }
        __atomic_store_n(&m_sleepParkFlag, 1U, __ATOMIC_RELEASE);
        for (std::uint32_t i = 0U; i < maxSpins; ++i)
        {
            if (__atomic_load_n(&m_sleepParkAck, __ATOMIC_ACQUIRE) != 0U)
            {
                return foundation::Status::ok();
            }
            foundation::PlatformSyncHooks::cpu_pause();
        }
        __atomic_store_n(&m_sleepParkFlag, 0U, __ATOMIC_RELEASE);
        return foundation::StatusCode::TimedOut;
#else
        (void)maxSpins;
        __atomic_store_n(&m_sleepParkFlag, 1U, __ATOMIC_RELEASE);
        __atomic_store_n(&m_sleepParkAck, 1U, __ATOMIC_RELEASE);
        return foundation::Status::ok();
#endif
    }

    /// @brief Releases Core 1 from sleep parking immediately after Light Sleep wake.
    void ResumeCore1AfterSleep(std::uint32_t maxSpins = 200000U) noexcept
    {
        __atomic_store_n(&m_sleepParkFlag, 0U, __ATOMIC_RELEASE);
#if defined(__XTENSA__)
        for (std::uint32_t i = 0U;
             i < maxSpins && __atomic_load_n(&m_sleepParkAck, __ATOMIC_ACQUIRE) != 0U; ++i)
        {
            foundation::PlatformSyncHooks::cpu_pause();
        }
#else
        (void)maxSpins;
        __atomic_store_n(&m_sleepParkAck, 0U, __ATOMIC_RELEASE);
#endif
    }

    /// @brief Returns true if Core 1 has acknowledged sleep parking.
    [[nodiscard]] bool IsCore1ParkedForSleep() const noexcept
    {
        return __atomic_load_n(&m_sleepParkAck, __ATOMIC_ACQUIRE) != 0U;
    }

    /// @brief Runs the Core 1 kernel loop (called by `Core1KernelMain()`).
    void RunCore1Entry() noexcept;

    /// @brief Executes one Core 1 scheduler iteration and feeds Core 1 watchdog (`TIMG1`).
    void RunCore1Step(std::uint64_t nowMs) noexcept;

    /// @brief Returns a diagnostic snapshot of current kernel runtime health.
    [[nodiscard]] KernelRuntimeStatus QueryStatus() const noexcept;

    [[nodiscard]] kernel::process::DualCoreScheduler& Scheduler() noexcept { return m_scheduler; }
    [[nodiscard]] kernel::process::DualCoreRuntime& DualCore() noexcept { return m_dualCore; }
    [[nodiscard]] kernel::core::DualCoreWatchdog& Watchdog() noexcept { return m_watchdog; }
    [[nodiscard]] kernel::core::MinidumpWriter& Minidump() noexcept { return m_minidump; }
    [[nodiscard]] kernel::core::WorldCallGate& CallGate() noexcept { return m_callGate; }
    [[nodiscard]] kernel::memory::ArenaManager& Arenas() noexcept { return *m_arenaManager; }
    [[nodiscard]] kernel::memory::PsramPoolManager& PsramPool() noexcept { return *m_psramPool; }
    [[nodiscard]] kernel::messaging::PubSubBroker& PubSub() noexcept { return *m_pubSub; }
    [[nodiscard]] kernel::messaging::RpcChannelBroker& Rpc() noexcept { return *m_rpc; }
    [[nodiscard]] kernel::architecture::realizations::esp32s3::Esp32S3InterruptTimerRuntime&
    SocRuntime() noexcept
    {
        return m_socRuntime;
    }

private:
    static std::uint64_t HookGetNowNs(void* ctx) noexcept;
    static void HookProgramTimerCompare(std::uint8_t coreId, std::uint64_t deadlineNs,
                                        void* ctx) noexcept;
    static void HookClearTimerIrq(std::uint8_t coreId, void* ctx) noexcept;
    static void HookRaiseIpi(std::uint8_t ipiChannel, void* ctx) noexcept;
    static void HookAckIpi(std::uint8_t ipiChannel, void* ctx) noexcept;
    static void HookParkLoop(volatile std::uint32_t* parkFlag, volatile std::uint32_t* ackFlag,
                             void* ctx) noexcept;
    static void HookWdtConfigure(std::uint8_t coreId, std::uint32_t timeoutMs, void* ctx) noexcept;
    static void HookWdtFeed(std::uint8_t coreId, void* ctx) noexcept;
    static void HookWdtDisable(std::uint8_t coreId, void* ctx) noexcept;
    static void HookWdtPanic(std::uint8_t stalledCoreId, std::uint64_t stallMs, void* ctx) noexcept;
    [[nodiscard]] static foundation::Status HookParkCore1ForFlash(void* ctx) noexcept;
    static void HookResumeCore1AfterFlash(void* ctx) noexcept;
    static void OnXtensaException(const GbxXtensaIsaRegisters& frame, GbxFaultReason reason,
                                  std::uint8_t coreId, void* ctx) noexcept;

    [[nodiscard]] foundation::Status
    InitializePsramPool(const KernelRuntimeConfig& config) noexcept;
    [[nodiscard]] foundation::Status
    PlacePsramKernelServices(SystemPsramWorkspace* workspace) noexcept;
    void ConfigureRuntimeHooks() noexcept;

    KernelSecondaryStacks m_stacks{};
    kernel::architecture::realizations::esp32s3::Esp32S3InterruptTimerRuntime m_socRuntime{};
    kernel::process::DualCoreScheduler m_scheduler{};
    kernel::process::DualCoreRuntime m_dualCore;
    mutable foundation::InterruptSafeSpinLock m_wdtLock{};
    kernel::core::DualCoreWatchdog m_watchdog{};
    kernel::core::MinidumpWriter m_minidump{};
    kernel::core::WorldCallGate m_callGate{};
    kernel::memory::ArenaManager* m_arenaManager{nullptr};
    kernel::memory::PsramPoolManager* m_psramPool{nullptr};
    kernel::messaging::PubSubBroker* m_pubSub{nullptr};
    kernel::messaging::RpcChannelBroker* m_rpc{nullptr};
    alignas(kernel::memory::PsramPoolManager)
        std::array<std::uint8_t, sizeof(kernel::memory::PsramPoolManager)> m_psramPoolStorage{};
    std::array<std::uint8_t, kernel::core::kPanicSlotBytes> m_panicScratch{};
    bool m_booted{false};
    bool m_vecbaseInstalled{false};
    bool m_interruptsRouted{false};
    bool m_psramPoolReady{false};
    bool m_core1Booted{false};
    bool m_watchdogsArmed{false};
    alignas(4) volatile std::uint32_t m_sleepParkFlag{0U};
    alignas(4) volatile std::uint32_t m_sleepParkAck{0U};
    std::uint32_t m_flashParkDepth{0U};
    Core1WorkFn m_core1WorkFn{nullptr};
    void* m_core1WorkCtx{nullptr};
    WifiTaskEntryFn m_core1WifiTaskEntry{nullptr};
    void* m_core1WifiTaskArg{nullptr};
    std::uint32_t m_core1WifiTaskId{0xFFFFFFFFU};
    std::uint64_t m_core1LastWorkMs{0ULL};
    std::uint64_t m_core1LastFeedMs{0ULL};
};

} // namespace gbx::system_image
