/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  System Image — LilyGO T-Deck Plus Integration | Module: gbx_tdeck_os
 * File:   TDeckPlusMain.cpp — Production ESP32-S3 boot & 60 FPS main loop.
 */
#include <array>
#include <cstdint>
#include <new>

#include "TDeckBoardStartup.hpp"
#include "TDeckFrameSchedule.hpp"
#include "TDeckInputPump.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPlusCrypto.hpp"
#include "TDeckPowerSupervisor.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckRuntimeAssembly.hpp"
#include "TDeckStorageClock.hpp"
#include "TDeckUsbDiag.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"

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
        , m_psram(detail::PrepareBoard(m_hw, m_power, m_battery, m_flash, m_store))
        , m_storageClock(m_flash, detail::InitStorageMetadata(*m_psram))
        , m_powerSup(m_power, m_battery, m_store, m_storageClock)
    {
    }
    [[noreturn]] void Run() noexcept
    {
        InitHardwareKernel();
        InitUiShell();
        m_powerSup.Initialize([](void* ctx) noexcept
                              { return static_cast<DesktopShell*>(ctx)->CheckpointBattery(); },
                              &m_ui->shell);
        auto* services = InitServices();
        m_lastInputMs = m_kernel.NowMs();
        RunMainLoop(m_ui->shell, *services);
    }

private:
    void InitHardwareKernel() noexcept
    {
        if (g_cryptoContext.Initialize())
        {
            gbx::api::security::RegisterCryptoBackend(&g_cryptoBackend);
        }
        KernelRuntimeConfig kCfg{};
        kCfg.psramWorkspace = m_psram;
        kCfg.watchdogTimeoutMs = esp::board::kBootWatchdogTimeoutMs;
        kCfg.bootNowMs = m_hw.MonotonicMs();
        kCfg.minidumpHooks = m_storageClock.MakeMinidumpHooks({});
        if (!m_kernel.Boot(kCfg).is_ok())
            for (;;)
                asm volatile("waiti 15");
        m_display.SetBusYieldCallback(&TDeckStorageClock::ShouldDisplayYieldCallback,
                                      &m_storageClock);
        m_display.Init();
        m_input.Init(true);
        (void)m_touch.Init(m_input);
        detail::LogTouchBootStatus(m_hw, m_touch, m_input);
        StorageClockConfig sCfg{};
        sCfg.flashParkHooks = m_kernel.MakeFlashCoreParkHooks();
        sCfg.minidumpWriter = &m_kernel.Minidump();
        const StorageMountReport sRep = m_storageClock.MountAll(sCfg);
        m_hw.LogLine(sRep.flashMounted ? (sRep.flashFormatted ? "[OS] /flash online (fmt=1)"
                                                              : "[OS] /flash online (fmt=0)")
                                       : "[OS] /flash failed");
        m_hw.LogLine(sRep.sdMounted ? "[OS] /sd online" : "[OS] /sd absent");
    }
    void InitUiShell() noexcept
    {
        using UiTree = api::user_interface::tree::UiTree;
        static_assert(Wave5PsramLayout::kBridgeSyncEnd + sizeof(UiTree) <=
                      SystemPsramWorkspace::kReservedMarginBytes);
        DesktopShell::AttachExternalUiTree(
            new (m_psram->reservedMargin.data() + Wave5PsramLayout::kBridgeSyncEnd) UiTree());
        m_ui = new (m_psram->shellStorage.data()) ShellWorkspace();
        auto& shell = m_ui->shell;
        auto& live = m_ui->live;
        shell.SetSystemActionCallback(&TDeckOsRunner::OnSystemAction, this);
        live.hostCtx = this;
        live.persistSettings = &TDeckOsRunner::OnPersistSettings;
        live.wifiRssiMeasured = true;
        shell.BindLiveContext(&live);
        detail::LoadPersistedSettingsIntoShell(m_storageClock, shell, live, m_kernel.NowMs());
        const auto t0 = esp::DisplaySt7789::ReadSystimerUs();
        shell.Render(m_psram->FramebufferPixels());
        const auto t1 = esp::DisplaySt7789::ReadSystimerUs();
        detail::DisplayPump first(shell.LastRenderedRegions());
        m_firstFrameOk =
            first.Present(m_storageClock.Arbiter(), m_storageClock.Spi2Slots().displaySlot,
                          m_display, m_psram->FramebufferPixels().data(), 10U);
        detail::LogFrame0Timing(m_hw, t0, t1, esp::DisplaySt7789::ReadSystimerUs());
        if (!m_firstFrameOk)
        {
            shell.MarkDirty();
        }
    }
    TDeckLiveServices* InitServices() noexcept
    {
        auto* services =
            new (m_svcBuf.data()) TDeckLiveServices(m_kernel, m_storageClock, *m_psram);
        m_ui->shell.SetInputLayout(
            api::input::KeyboardLayout::is_russian(services->Ime().ActiveLayout()));
        services->SetFastbootLatchCallback(&TDeckOsRunner::OnFastbootLatch, this);
        const auto aRep = m_assembly.Initialize(m_kernel, m_storageClock, *services, *m_psram,
                                                m_ui->live, &m_store);
        const auto lRep = services->StartAll(m_kernel.NowMs());
        if (auto* pump = m_assembly.RadioAudio())
            pump->AttachMicrophone(detail::Microphone(m_input));
        const bool rOk = m_assembly.StartRadioCore1(m_kernel);
        m_hw.LogLine((aRep.all18Bound && lRep.daemonsStarted == TDeckLiveServices::kDaemonCount &&
                      lRep.audioReady && lRep.gnssReady && lRep.meshReady && rOk)
                         ? "[OS] Live services + 18 bindings + Core1 online"
                         : "[OS] Live services partial");
        return services;
    }
    // Extend the sleep-adjusted 32-bit clock across rollovers for battery and idle deadlines.
    std::uint64_t PowerNowMs(std::uint64_t previous) const noexcept
    {
        const auto elapsed = m_hw.MonotonicMs() - static_cast<std::uint32_t>(previous);
        return previous + elapsed;
    }
    [[noreturn]] void RunMainLoop(DesktopShell& shell, TDeckLiveServices& services) noexcept
    {
        detail::FrameSchedule frame;
        auto powerNowMs = m_lastInputMs;
        for (;;)
        {
            const auto nowMs = m_kernel.NowMs();
            if (!m_kernel.CheckWatchdogs(nowMs).is_ok() ||
                !m_kernel.FeedCore0Watchdog(nowMs).is_ok())
                continue;
            powerNowMs = PowerNowMs(powerNowMs);
            if (frame.BatteryDue(powerNowMs))
            {
                const auto sample = m_powerSup.SampleBattery();
                shell.SetBatteryState(sample.percent, sample.charging, sample.valid,
                                      sample.lowWarning, sample.criticalWarning);
                if (sample.criticalShutdown)
                {
                    if (!m_powerSup.LastFlushSucceeded())
                        m_hw.LogLine("[OS] Critical battery checkpoint failed after retry");
                    m_hw.PowerOff();
                    for (;;)
                    {
                    }
                }
            }
            const auto source =
                detail::PumpShellInputs(m_input, m_touch, m_keyboard, services, shell, nowMs,
                                        m_display.IsSleeping(), m_periph.IsTouchSleeping());
            m_powerSup.FinishWakePoll(source);
            const bool input = source != api::power::WakeSource::Unknown;
            if (input)
            {
                m_lastInputMs = powerNowMs;
                m_manualSleep = false;
            }
            if (m_sleepRequested)
            {
                m_manualSleep = true;
                m_sleepRequested = false;
            }
            const auto& br = m_battery.LastReading();
            const auto target = m_powerSup.Evaluate(pwr::PowerGovernorInputs{
                powerNowMs, m_lastInputMs, detail::MapProfile(shell.ActiveProfile()),
                shell.IsAnimating(), shell.NeedsContinuousTick(), shell.NeedsGpsFix(), br.charging,
                br.voltageMv, br.percent, br.criticalShutdown, br.valid, br.lowWarning,
                m_manualSleep, br.usbPresent});
            detail::UpdateKeyboardLight(m_input, services, shell, target, nowMs);
            const bool ready = ApplyPowerTarget(shell, target, br, services);
            if (input && !target.displaySleep &&
                m_power.CurrentFrequency() != detail::MapCpuFreq(240U))
                (void)m_power.SetCpuFrequency(detail::MapCpuFreq(240U));
            if (ready && !target.displaySleep)
            {
                if (frame.Present(shell, m_kernel.NowMs(), input, m_storageClock.Arbiter(),
                                  m_storageClock.Spi2Slots().displaySlot, m_display,
                                  m_psram->FramebufferPixels()))
                {
                    m_firstFrameOk = true;
                }
            }
            else if (target.displaySleep)
            {
                frame.display = detail::DisplayPump{};
            }
            Background(shell, services, frame, m_kernel.NowMs());
            if (ready && !frame.display.Pending() &&
                detail::SleepOrIdle(m_powerSup, m_kernel, m_input, m_keyboard, shell, target,
                                    m_kernel.NowMs(),
                                    m_touch.IsDetected() && !m_periph.IsTouchSleeping()))
            {
                m_manualSleep = false;
                m_lastInputMs = PowerNowMs(powerNowMs);
            }
        }
    }
    void Background(DesktopShell& shell, TDeckLiveServices& services, detail::FrameSchedule& frame,
                    std::uint64_t nowMs) noexcept
    {
        // RPC deadlines must advance even on frames that skip the link pump.
        (void)m_kernel.Ipc().Tick(foundation::MonotonicTime{nowMs * 1000000ULL});
        if (frame.MaintenanceDue(nowMs))
        {
            if (!m_kernel.PanicStorageFailed() &&
                m_powerSup.TryConfirmActiveOtaSlot({m_kernel.QueryStatus().core1Running,
                                                    m_storageClock.IsFlashMounted(), m_firstFrameOk,
                                                    m_display.TransferErrorCount(), nowMs}))
            {
                m_hw.LogLine("[OS] OTA slot confirmed healthy");
            }
            detail::PushLiveClockGnss(nowMs, m_storageClock, services, shell);
        }
        if (frame.ServicesDue(nowMs))
        {
            detail::PollUsbDiagCommand(m_hw, m_touch, m_input, m_storageClock, m_assembly,
                                       m_ui->live, shell);
            services.TickAll(nowMs);
        }
        else if (frame.LinkDue(nowMs))
        {
            const bool telemetry = shell.CurrentApp() == ActiveAppId::Profiles ||
                                   shell.CurrentApp() == ActiveAppId::FileManager;
            m_assembly.TickCore0(nowMs,
                                 telemetry && !frame.display.Pending() && !shell.IsAnimating());
        }
        else if (services.IsAudioStreamActive())
        {
            m_assembly.PumpAudio(nowMs);
        }
        m_powerSup.SetWakeLock(WakeLockFlag::WifiBurst, services.IsWifiBurstActive());
        m_powerSup.SetWakeLock(WakeLockFlag::AudioStream, services.IsAudioStreamActive());
        m_powerSup.SetWakeLock(WakeLockFlag::UsbMsc,
                               services.IsUsbMscActive() || detail::IsUsbSerialHostActive(nowMs));
    }
    bool ApplyPowerTarget(DesktopShell& shell, const pwr::PowerTargetState& t,
                          const esp::BatteryReading& br, TDeckLiveServices& services) noexcept
    {
        if (const auto cpu = detail::MapCpuFreq(t.targetCpuFreqMhz);
            m_power.CurrentFrequency() != cpu)
        {
            (void)m_power.SetCpuFrequency(cpu);
        }
        if (!detail::ApplyDisplaySleepState(m_storageClock, t, m_display, m_periph, m_input,
                                            m_touch, m_keyboard, services.Ime(), shell))
            return false;
        using Profile = hardware::abstract::GnssPowerSaveProfile;
        services.ApplyGnssPower(!t.gpsEnabled, m_hw.MonotonicMs());
        auto* pump = m_assembly.RadioAudio();
        if (pump)
            pump->RequestRadioMode(detail::MapLoraMode(t.loraMode));
        const auto remTenths = static_cast<std::uint16_t>(t.estimatedRemainingMinutes / 6U);
        shell.SetPowerTelemetry(
            {br.voltageMv, t.targetCpuFreqMhz, t.estimatedCurrentMa, remTenths,
             static_cast<std::uint8_t>(t.tier), t.targetBacklightPercent,
             static_cast<std::uint8_t>(t.loraMode),
             services.Gnss().power_save_profile() == Profile::SoftwareBackupStandby, br.usbPresent,
             static_cast<std::uint8_t>(m_powerSup.LastWakeReport().primary_source)});
        return true;
    }
    static void OnPersistSettings(void* ctx, const LiveSettingsSnapshot& snap) noexcept
    {
        auto* s = static_cast<TDeckOsRunner*>(ctx);
        s->m_ui->live.settingsSaved =
            detail::SavePersistedSettingsSnapshot(s->m_storageClock, s->m_ui->live, snap);
    }
    [[nodiscard]] static foundation::Status OnFastbootLatch(void* ctx, std::uint32_t) noexcept
    {
        auto* s = static_cast<TDeckOsRunner*>(ctx);
        hardware::realizations::ScopedFlashPeerCorePark park(s->m_kernel.MakeFlashCoreParkHooks());
        if (!park.ParkStatus().is_ok())
            return park.ParkStatus();
        return s->m_store.RequestBootMode(bl::BootRequestMode::Fastboot);
    }
    static void OnSystemAction(void* ctx, SystemAction action) noexcept
    {
        auto* s = static_cast<TDeckOsRunner*>(ctx);
        if (action == SystemAction::PanicWipe && s->m_assembly.OsServices())
            s->m_assembly.OsServices()->ExecutePanicWipe();
        detail::DispatchShellSystemAction(action, s->m_storageClock, s->m_ui->live, s->m_store,
                                          s->m_hw, [s]() noexcept { s->m_sleepRequested = true; });
    }
    esp::HardwareBringup& m_hw;
    esp::PowerControlEsp32S3& m_power;
    esp::BatteryAdcEsp32S3& m_battery;
    esp::PeripheralPowerEsp32S3 m_periph{};
    esp::FlashStorage m_flash;
    esp::DisplaySt7789 m_display{};
    esp::InputTDeck m_input{};
    esp::TouchGt911 m_touch{};
    detail::TDeckKeyboardState m_keyboard{};
    bl::BootMetadataStore m_store;
    TDeckKernelRuntime m_kernel{};
    SystemPsramWorkspace* m_psram;
    TDeckStorageClock m_storageClock;
    TDeckPowerSupervisor m_powerSup;
    TDeckRuntimeAssembly m_assembly{};
    ShellWorkspace* m_ui{};
    alignas(TDeckLiveServices) std::array<std::uint8_t, sizeof(TDeckLiveServices)> m_svcBuf{};
    std::uint64_t m_lastInputMs{};
    bool m_manualSleep{};
    bool m_sleepRequested{};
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
