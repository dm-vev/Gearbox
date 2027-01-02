/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   KernelStubMain.cpp
 *
 * Minimal World0 diagnostic kernel stub used to validate Stage2 chainloading,
 * A/B OTA slot confirmation, ST7789 status rendering, and trackball-triggered
 * reboot back into Fastboot recovery. Static storage only; zero heap.
 */

#include <new>

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/RecoveryRenderer.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

alignas(16) u16 g_stubFramebuffer[kFramebufferPixels];

class KernelStubApp
{
public:
    KernelStubApp() noexcept
        : m_hw(HardwareBringup::Instance())
        , m_flash(true)
        , m_store(m_flash)
    {
    }

    [[noreturn]] void Run() noexcept
    {
        m_hw.DisableWatchdogs();
        m_hw.ConfigureWatchdog(board::kBootWatchdogTimeoutMs);
        m_hw.EnableSystimer();
        m_hw.LatchBoardPower();

        m_hw.LogLine("=== Gearbox6 Kernel Stub Booted ===");

        if (!m_flash.Init().is_ok())
        {
            m_hw.PowerOff();
            for (;;)
            {
            }
        }
        m_display.Init();
        m_input.Init(false);

        BootOtaMetadata ota{};
        const bool otaValid = m_store.LoadOta(ota);
        bool confirmed = false;

        if (otaValid &&
            ota.slots[static_cast<usize>(ota.active_slot)].health_state ==
                BootSlotHealthState::PendingVerify &&
            ota.confirm_active_slot().is_ok())
        {
            confirmed = m_store.CommitOta(ota).is_ok();
        }

        const bool isSlotB = (ota.active_slot == BootSlotId::SlotB);
        m_hw.Log("[KernelStub] Slot ");
        m_hw.Log(isSlotB ? "B" : "A");
        m_hw.LogLine(confirmed ? " -> ConfirmedHealthy" : " -> ConfirmSkipped");

        DrawStatusScreen(isSlotB, confirmed);

        bool waitRelease = m_input.ReadBootTrackball().click;
        for (;;)
        {
            m_hw.FeedWatchdog();
            const BootTrackballState tb = m_input.ReadBootTrackball();
            if (waitRelease)
            {
                if (!tb.click)
                {
                    waitRelease = false;
                }
            }
            else if (tb.click)
            {
                waitRelease = true;
                RequestFastbootReboot();
            }

            m_hw.DelayUs(10000);
        }
    }

private:
    void DrawStatusScreen(bool isSlotB, bool confirmed) noexcept
    {
        Canvas canvas(g_stubFramebuffer);
        canvas.Clear(palette::kBlack);

        canvas.FillRect(0, 0, kRecoveryDisplayWidth, 28, palette::kBar);
        canvas.DrawRule(28);
        canvas.DrawText(12, 8, "Gearbox6 OS  //  Kernel Stub", palette::kInk, 0);

        canvas.FillRect(16, 48, 288, 124, palette::kBar);
        canvas.FillRect(16, 48, 288, 2, confirmed ? palette::kOk : palette::kWarn);
        canvas.DrawText(32, 82,
                        isSlotB ? "Active Slot: B  (0x220000)" : "Active Slot: A  (0x020000)",
                        palette::kBlue, 0);
        canvas.DrawText(32, 110,
                        confirmed ? "Status: ConfirmedHealthy" : "Status: OTA Meta Unconfirmed",
                        confirmed ? palette::kOk : palette::kWarn, 0);
        canvas.DrawText(32, 138, board::kBoardHardwareLabel.data(), palette::kMeta, 0);

        canvas.FillRect(0, 212, kRecoveryDisplayWidth, 28, palette::kBar);
        canvas.DrawRule(212);
        canvas.DrawText(12, 220, "Press Trackball CLICK -> Fastboot", palette::kMeta, 0);

        m_display.BlitRgb565(g_stubFramebuffer);
    }

    void RequestFastbootReboot() noexcept
    {
        m_hw.LogLine("[KernelStub] Trackball click -> requesting Fastboot...");

        if (!m_store.RequestBootMode(BootRequestMode::Fastboot).is_ok())
        {
            m_hw.LogLine("[KernelStub] Warning: failed to persist Fastboot request");
            return;
        }
        m_hw.Reboot();
    }

    HardwareBringup& m_hw;
    FlashStorage m_flash;
    DisplaySt7789 m_display{};
    InputTDeck m_input{};
    BootMetadataStore m_store;
};

alignas(KernelStubApp) u8 g_kernelStubStorage[sizeof(KernelStubApp)];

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

    auto* app = new (gbx::bootloader::esp32s3::g_kernelStubStorage)
        gbx::bootloader::esp32s3::KernelStubApp();
    app->Run();
}
