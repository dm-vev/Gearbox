/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckPlusMain.cpp
 *
 * Exact 10-step ESP32-S3 production boot & main loop:
 *   1. Early WDT + Systimer + PowerLatch + GateUnusedPeripherals + Battery ADC
 *   2. PLL 240 MHz + Flash/PSRAM OPI 80 MHz cache & EXTMEM MMU mapping
 *   3. InitSystemPsramWorkspace() (@ 0x3C800000, zero PSRAM touch before step 2!)
 *   4. CryptoAccel + HmacEfuse initialization
 *   5. TDeckKernelRuntime::Boot() (VECBASE, PsramPool @ 0x3C900000, Core 1, WDTs)
 *   6. TDeckStorageClock::MountAll() (SPI2, /flash w/ Core 1 park, panic, /sd, RTC)
 *   7. DisplaySt7789 (SPI2 yield hook) + InputTDeck + TouchGt911
 *   8. Placement-new DesktopShell in PSRAM + persisted settings + first GDMA frame
 *   9. TDeckLiveServices::StartAll() (14 daemons, XIP, LoRa, Wi-Fi, Audio, GPS, USB)
 *  10. Main tick / render / dual-core WDT / delayed-OTA-confirm / LightSleep loop
 */

#include <array>
#include <cstdint>
#include <new>

#include "TDeckInputPump.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPlusCrypto.hpp"
#include "TDeckPowerSupervisor.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Api/Input/TouchGestureRecognizer.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/PeripheralPowerEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Bootloader/Esp32S3/TouchGt911.hpp"

namespace gbx::system_image
{
namespace
{

namespace bl = gbx::bootloader;
namespace esp = gbx::bootloader::esp32s3;
namespace pwr = gbx::environment::power_profile_service;
using namespace gbx::apps::desktop_shell;

detail::TDeckCryptoContext g_cryptoContext{};
const gbx::api::security::CryptoHardwareBackend g_cryptoBackend{
    detail::HwSha256Block, detail::HwAes256EncryptBlock, detail::HwTrngWord, &g_cryptoContext};

class TDeckOsRunner
{
public:
    TDeckOsRunner() noexcept
        : m_hw(esp::HardwareBringup::Instance())
        , m_power(esp::PowerControlEsp32S3::Instance())
        , m_battery(esp::BatteryAdcEsp32S3::Instance())
        , m_flash(true)
        , m_store(m_flash)
        , m_storageClock(m_flash)
        , m_powerSup(m_power, m_battery, m_store, m_storageClock)
    {
    }

    [[noreturn]] void Run() noexcept
    {
        InitHardwareKernel();
        auto* shell = InitUiShell();
        auto* services = InitServices();
        m_lastInputMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
        RunMainLoop(*shell, *services);
    }

private:
    void InitHardwareKernel() noexcept
    {
        m_hw.DisableWatchdogs();
        m_hw.ConfigureWatchdog(esp::board::kBootWatchdogTimeoutMs);
        m_hw.EnableSystimer();
        m_hw.LatchBoardPower();
        m_power.GateUnusedPeripherals();
        m_battery.Init();
        m_powerSup.Initialize();
        (void)esp::SocBringup::ConfigureCpuPll240Mhz();
        (void)esp::SocBringup::ConfigureExtMemCaches();
        m_psram = InitSystemPsramWorkspace();
        if (g_cryptoContext.Initialize())
        {
            gbx::api::security::RegisterCryptoBackend(&g_cryptoBackend);
        }
        KernelRuntimeConfig kCfg{};
        kCfg.psramWorkspace = m_psram;
        kCfg.watchdogTimeoutMs = esp::board::kBootWatchdogTimeoutMs;
        kCfg.bootNowMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
        kCfg.minidumpHooks = m_storageClock.MakeMinidumpHooks({});
        m_hw.LogLine(m_kernel.Boot(kCfg).is_ok() ? "[OS] Kernel online" : "[OS] Kernel degraded");
        // Step 7 before Step 6's SPI2 arbiter so DisplaySt7789::Init() never resets USR_MISO.
        m_display.SetBusYieldCallback(&TDeckStorageClock::ShouldDisplayYieldCallback,
                                      &m_storageClock);
        m_display.Init();
        m_input.Init(true);
        (void)m_touch.Init(m_input);
        m_flash.Init();
        StorageClockConfig sCfg{};
        sCfg.flashParkHooks = m_kernel.MakeFlashCoreParkHooks();
        sCfg.minidumpWriter = &m_kernel.Minidump();
        const StorageMountReport sRep = m_storageClock.MountAll(sCfg);
        m_hw.LogLine(sRep.flashMounted ? "[OS] /flash online" : "[OS] /flash failed");
        m_hw.LogLine(sRep.sdMounted ? "[OS] /sd online" : "[OS] /sd absent");
    }

    DesktopShell* InitUiShell() noexcept
    {
        auto* shell = new (m_psram->shellStorage.data()) DesktopShell();
        shell->SetSystemActionCallback(&TDeckOsRunner::OnSystemAction, this);
        const auto theme = m_storageClock.Settings().Theme();
        if (theme.has_value() && theme.value() == "daylight")
            shell->SetThemeMode(DesktopShell::UiThemeMode::DaylightHighContrast);
        const auto lang = m_storageClock.Settings().Language();
        if (lang.has_value() && lang.value() == "ru")
            shell->SetLocale(DesktopShell::Locale::Russian);
        shell->Render(m_psram->FramebufferPixels());
        ArbitratedBlit(reinterpret_cast<const bl::u16*>(m_psram->framebuffer.data()));
        m_firstFrameOk = (m_display.LastDmaDiagnostics().timeoutCount == 0U);
        m_periph.SetGpsBackupMode(true);
        m_periph.ConfigureLoraPowerMode(esp::LoraHardwarePowerMode::RxDutyCycle);
        return shell;
    }

    void ArbitratedBlit(const bl::u16* pixels) noexcept
    {
        const auto lease =
            m_storageClock.Arbiter().AcquireBus(m_storageClock.Spi2Slots().displaySlot);
        m_display.BlitRgb565(pixels);
        if (lease.has_value())
            (void)m_storageClock.Arbiter().ReleaseBus(lease.value().ticketId);
    }

    TDeckLiveServices* InitServices() noexcept
    {
        auto* services =
            new (m_servicesStorage.data()) TDeckLiveServices(m_kernel, m_storageClock, *m_psram);
        services->SetFastbootLatchCallback(&TDeckOsRunner::OnFastbootLatch, this);
        const LiveServicesBootReport lRep =
            services->StartAll(static_cast<std::uint64_t>(m_hw.MonotonicMs()));
        m_hw.LogLine(lRep.daemonsStarted == TDeckLiveServices::kDaemonCount
                         ? "[OS] 14 daemons online"
                         : "[OS] Daemon startup partial");
        return services;
    }

    [[noreturn]] void RunMainLoop(DesktopShell& shell, TDeckLiveServices& services) noexcept
    {
        for (;;)
        {
            const std::uint64_t nowMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
            m_hw.FeedWatchdog();
            (void)m_kernel.FeedCore0Watchdog(nowMs);
            (void)m_kernel.CheckWatchdogs(nowMs);
            const auto kStat = m_kernel.QueryStatus();
            if (m_powerSup.TryConfirmActiveOtaSlot(
                    {kStat.core1Running, m_storageClock.IsFlashMounted(), m_firstFrameOk,
                     m_display.LastDmaDiagnostics().timeoutCount, nowMs}))
            {
                m_hw.LogLine("[OS] OTA slot confirmed healthy");
            }
            UpdateBatteryInputs(shell, nowMs);
            services.TickAll(nowMs);
            m_powerSup.SetWakeLock(WakeLockFlag::WifiBurst, services.IsWifiBurstActive());
            m_powerSup.SetWakeLock(WakeLockFlag::AudioStream, services.IsAudioStreamActive());
            m_powerSup.SetWakeLock(WakeLockFlag::UsbMsc, services.IsUsbMscActive());
            const esp::BatteryReading& br = m_battery.LastReading();
            const pwr::PowerTargetState target = m_powerSup.Evaluate(pwr::PowerGovernorInputs{
                nowMs, m_lastInputMs, detail::MapProfile(shell.ActiveProfile()),
                shell.IsAnimating(), shell.NeedsContinuousTick(), shell.NeedsGpsFix(), br.charging,
                br.voltageMv, br.percent, br.criticalShutdown});
            if (br.valid && target.criticalShutdown)
            {
                (void)m_storageClock.SyncAllMounted();
                m_hw.PowerOff();
                for (;;)
                {
                }
            }
            ApplyPowerTarget(shell, target, br);
            TickRender(shell, target, nowMs);
            SleepOrIdle(target);
        }
    }

    void UpdateBatteryInputs(DesktopShell& shell, std::uint64_t nowMs) noexcept
    {
        if ((nowMs - m_lastBatterySampleMs) >= 2000ULL || m_lastBatterySampleMs == 0ULL)
        {
            m_lastBatterySampleMs = nowMs;
            const esp::BatteryReading br = m_battery.Sample();
            shell.SetBatteryState(br.percent, br.charging);
        }
        if (detail::PumpShellInputs(m_input, m_touch, m_gesture, shell, nowMs))
        {
            m_lastInputMs = nowMs;
        }
    }

    void TickRender(DesktopShell& shell, const pwr::PowerTargetState& target,
                    std::uint64_t nowMs) noexcept
    {
        if (shell.IsAnimating() || shell.NeedsContinuousTick() || (nowMs - m_lastTickMs) >= 1000ULL)
        {
            m_lastTickMs = nowMs;
            shell.Tick(nowMs);
        }
        if (!target.displaySleep && shell.NeedsRender(nowMs))
        {
            shell.Render(m_psram->FramebufferPixels());
            ArbitratedBlit(reinterpret_cast<const bl::u16*>(m_psram->framebuffer.data()));
        }
    }

    void ApplyPowerTarget(DesktopShell& shell, const pwr::PowerTargetState& t,
                          const esp::BatteryReading& br) noexcept
    {
        const esp::CpuFreqProfileMhz cpu = detail::MapCpuFreq(t.targetCpuFreqMhz);
        if (m_power.CurrentFrequency() != cpu)
            (void)m_power.SetCpuFrequency(cpu);
        if (t.displaySleep && !m_display.IsSleeping())
        {
            m_display.EnterSleep();
            m_periph.SetTouchSleep(true);
            m_input.SetI2cSuspended(true);
        }
        else if (!t.displaySleep && m_display.IsSleeping())
        {
            m_input.SetI2cSuspended(false);
            m_periph.SetTouchSleep(false);
            m_gesture.Reset();
            m_display.ExitSleep(t.targetBacklightPercent);
            shell.MarkDirty();
        }
        if (!t.displaySleep && m_display.BacklightPercent() != t.targetBacklightPercent)
            m_display.SetBacklightPercent(t.targetBacklightPercent);
        const esp::LoraHardwarePowerMode lora = detail::MapLoraMode(t.loraMode);
        if (m_periph.LoraPowerMode() != lora)
            m_periph.ConfigureLoraPowerMode(lora);
        const auto remTenths = static_cast<std::uint16_t>(t.estimatedRemainingMinutes / 6U);
        shell.SetPowerTelemetry({br.voltageMv, t.targetCpuFreqMhz, t.estimatedCurrentMa, remTenths,
                                 static_cast<std::uint8_t>(t.tier), t.targetBacklightPercent,
                                 static_cast<std::uint8_t>(t.loraMode), m_periph.IsGpsInBackup()});
    }

    void SleepOrIdle(const pwr::PowerTargetState& target) noexcept
    {
        if (target.enterLightSleep && target.lightSleepSliceMs > 0U &&
            !m_powerSup.IsSleepInhibited())
        {
            (void)m_powerSup.TryEnterLightSleep(target);
            return;
        }
        const bl::u32 raw = static_cast<bl::u32>(target.inputPollIntervalMs);
        const bl::u32 budgetMs = (target.tier == pwr::PowerTier::Active && raw > 8U) ? 8U : raw;
        for (bl::u32 i = 0U; i < budgetMs && !m_input.HasAnyTrackballActivity(); ++i)
        {
            m_hw.DelayUs(1000U);
        }
    }

    [[nodiscard]] static foundation::Status OnFastbootLatch(void* ctx, std::uint32_t) noexcept
    {
        auto* self = static_cast<TDeckOsRunner*>(ctx);
        bl::BootControlBlock bcb = bl::BootMetadataStore::DefaultControlBlock();
        (void)self->m_store.LoadControlBlock(bcb);
        bcb.request_mode = bl::BootRequestMode::Fastboot;
        return self->m_store.CommitControlBlock(bcb);
    }

    static void OnSystemAction(void* ctx, SystemAction action) noexcept
    {
        auto* self = static_cast<TDeckOsRunner*>(ctx);
        (void)self->m_storageClock.SyncAllMounted();
        if (action == SystemAction::PowerOff)
        {
            self->m_hw.PowerOff();
            return;
        }
        bl::BootControlBlock bcb = bl::BootMetadataStore::DefaultControlBlock();
        (void)self->m_store.LoadControlBlock(bcb);
        bcb.request_mode = (action == SystemAction::RebootFastboot) ? bl::BootRequestMode::Fastboot
                                                                    : bl::BootRequestMode::Recovery;
        if (!self->m_store.CommitControlBlock(bcb).is_ok())
        {
            self->m_hw.LogLine("[OS] Warning: reboot mode write failed");
        }
        self->m_hw.Reboot();
    }

    esp::HardwareBringup& m_hw;
    esp::PowerControlEsp32S3& m_power;
    esp::BatteryAdcEsp32S3& m_battery;
    esp::PeripheralPowerEsp32S3 m_periph{};
    esp::FlashStorage m_flash;
    esp::DisplaySt7789 m_display{};
    esp::InputTDeck m_input{};
    esp::TouchGt911 m_touch{};
    gbx::api::input::TouchGestureRecognizer m_gesture{};
    bl::BootMetadataStore m_store;
    TDeckKernelRuntime m_kernel{};
    TDeckStorageClock m_storageClock;
    TDeckPowerSupervisor m_powerSup;
    SystemPsramWorkspace* m_psram{nullptr};
    alignas(
        TDeckLiveServices) std::array<std::uint8_t, sizeof(TDeckLiveServices)> m_servicesStorage{};
    std::uint64_t m_lastInputMs{0ULL};
    std::uint64_t m_lastBatterySampleMs{0ULL};
    std::uint64_t m_lastTickMs{0ULL};
    bool m_firstFrameOk{false};
};

alignas(TDeckOsRunner) std::array<std::uint8_t, sizeof(TDeckOsRunner)> g_runnerStorage{};

} // namespace
} // namespace gbx::system_image

extern "C"
#if defined(__XTENSA__)
    __attribute__((section(".entry.text"), noreturn))
#endif
    void
    call_start_cpu0()
{
    gbx::bootloader::esp32s3::startup::ZeroBss();
    gbx::bootloader::esp32s3::startup::RunConstructors();
    (new (gbx::system_image::g_runnerStorage.data()) gbx::system_image::TDeckOsRunner())->Run();
}
