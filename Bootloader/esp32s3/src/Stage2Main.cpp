/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   Stage2Main.cpp
 *
 * Primary ESP32-S3 Stage-2 bootloader entry point: brings up 240 MHz PLL,
 * arms the boot watchdog, evaluates OTA/trackball/reset boot policy, writes
 * RTC boot hints, and chainloads the selected kernel or recovery partition.
 */

#include <new>

#include "gbx/Bootloader/BootDecisionEngine.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/ImageChainloader.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr u32 kRtcHintFastboot = 0x47424642;     // "GBFB"
constexpr u32 kRtcHintFactoryReset = 0x47424652; // "GBFR"

class Stage2Bootloader
{
public:
    Stage2Bootloader() noexcept
        : m_hw(HardwareBringup::Instance())
        , m_flash(false)
        , m_chainloader(m_flash)
    {
    }

    [[noreturn]] void Run() noexcept
    {
        m_hw.EarlyInit();
        if (!SocBringup::ConfigureCpuPll240Mhz())
        {
            m_hw.LogLine("[Stage2] PLL failed");
        }
        m_hw.ConfigureWatchdog(board::kBootWatchdogTimeoutMs);

        m_hw.LogLine("=== Gearbox6 Stage-2 Bootloader ===");
        const u32 resetReason = m_hw.ResetReasonCpu0();
        m_hw.Log("[Stage2] Reset reason: ");
        m_hw.LogHex(resetReason);
        m_hw.Log("  CPU MHz: ");
        m_hw.LogHex(m_hw.CpuFrequencyMhz());
        m_hw.LogLine("");

        if (!m_flash.Init().is_ok())
        {
            m_hw.PowerOff();
            for (;;)
            {
            }
        }
        m_input.Init(false); // Direct ESP32-S3 GPIOs only during early boot (never I2C).

        const BootTrackballState tb = m_input.ReadBootTrackball();
        BootSelector selector(m_flash);
        const bool emergency = regs::ReadReg(regs::kRtcCntlStore0Reg) == kRtcRecoveryFallback;
        const BootDecision decision =
            emergency ? BootDecision{} : selector.SelectTarget(tb, resetReason);

        LogDecision(decision);
        WriteRtcHint(decision);

        const BootPartitionEntry* primary = BootSelector::PartitionForSlot(
            decision.metadata_valid ? decision.target : BootSlotId::Recovery);
        if (primary != nullptr)
        {
            TryBootPartition(*primary, "Primary");
        }

        const BootPartitionEntry* recovery = find_partition(BootPartitionId::Recovery);
        if (recovery != nullptr && primary != recovery)
        {
            m_hw.LogLine("[Stage2] Recovery");
            TryBootPartition(*recovery, "Recovery");
        }

        m_hw.LogLine("[Stage2] No image");
        for (;;)
        {
            m_hw.FeedWatchdog();
            m_hw.DelayUs(500000);
        }
    }

private:
    static const char* SlotLabel(BootSlotId slot) noexcept
    {
        switch (slot)
        {
        case BootSlotId::SlotA:
            return "kernel_a";
        case BootSlotId::SlotB:
            return "kernel_b";
        case BootSlotId::Recovery:
            return "recovery";
        }
        return "unknown";
    }

    void LogDecision(const BootDecision& decision) noexcept
    {
        m_hw.Log("[Stage2] Decision target: ");
        m_hw.Log(SlotLabel(decision.target));
        m_hw.Log("  reason_code=");
        m_hw.LogHex(static_cast<u32>(decision.reason));
        m_hw.Log("  fastboot=");
        m_hw.Log(decision.start_in_fastboot ? "1" : "0");
        m_hw.LogLine("");
    }

    void WriteRtcHint(const BootDecision& decision) noexcept
    {
        // Hand one-shot launch mode hint to Recovery via RTC STORE0.
        if (decision.start_in_fastboot)
        {
            regs::WriteReg(regs::kRtcCntlStore0Reg, kRtcHintFastboot);
        }
        else if (decision.factory_reset_requested)
        {
            regs::WriteReg(regs::kRtcCntlStore0Reg, kRtcHintFactoryReset);
        }
        else
        {
            regs::WriteReg(regs::kRtcCntlStore0Reg, 0);
        }
    }

    void TryBootPartition(const BootPartitionEntry& part, const char* role) noexcept
    {
        m_hw.Log("[Stage2] Loading ");
        m_hw.Log(part.label);
        m_hw.Log(" @ ");
        m_hw.LogHex(part.offset_bytes);
        m_hw.LogLine("");

        const Status st = m_chainloader.Chainload(part.offset_bytes, part.size_bytes);
        m_hw.Log("[Stage2] ");
        m_hw.Log(role);
        m_hw.Log(" load failed, status=");
        m_hw.LogHex(static_cast<u32>(st.code()));
        m_hw.LogLine("");
    }

    HardwareBringup& m_hw;
    FlashStorage m_flash;
    InputTDeck m_input{};
    ImageChainloader m_chainloader;
};

alignas(Stage2Bootloader) u8 g_stage2Storage[sizeof(Stage2Bootloader)];

} // namespace
} // namespace gbx::bootloader::esp32s3

extern "C"
#if defined(__XTENSA__)
    __attribute__((section(".entry.text"), noreturn))
#endif
    void
    call_start_cpu0()
{
    gbx::bootloader::esp32s3::startup::ZeroBss();
    gbx::bootloader::esp32s3::startup::RunConstructors();

    auto* bootloader = new (gbx::bootloader::esp32s3::g_stage2Storage)
        gbx::bootloader::esp32s3::Stage2Bootloader();
    bootloader->Run();
}
