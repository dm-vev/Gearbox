/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  System Image — LilyGO T-Deck Plus Integration | Module: gbx_tdeck_os
 * File:   TDeckPlusMain.cpp — Production ESP32-S3 boot & 60 FPS main loop.
 */

#include <array>
#include <cstdint>
#include <new>

#include "TDeckFrameSchedule.hpp"
#include "TDeckInputPump.hpp"
#include "TDeckKernelRuntime.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPlusCrypto.hpp"
#include "TDeckPowerSupervisor.hpp"
#include "TDeckPsramWorkspace.hpp"
#include "TDeckRuntimeAssembly.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"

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
        m_shell = InitUiShell();
        auto* services = InitServices();
        m_lastInputMs = m_hw.MonotonicMs();
        RunMainLoop(*m_shell, *services);
    }

private:
    void RebootToMode(bl::BootRequestMode m) noexcept
    {
        detail::RebootWithBcbMode(m_store, m_hw, m);
    }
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
        if (!esp::SocBringup::ConfigureExtMemCaches())
        {
            m_hw.LogLine("[OS] FATAL: OPI PSRAM init failed -> Recovery");
            m_flash.Init();
            RebootToMode(bl::BootRequestMode::Recovery);
        }
        m_psram = InitSystemPsramWorkspace();
        if (g_cryptoContext.Initialize())
        {
            gbx::api::security::RegisterCryptoBackend(&g_cryptoBackend);
        }
        KernelRuntimeConfig kCfg{};
        kCfg.psramWorkspace = m_psram;
        kCfg.watchdogTimeoutMs = esp::board::kBootWatchdogTimeoutMs;
        kCfg.bootNowMs = m_hw.MonotonicMs();
        kCfg.minidumpHooks = m_storageClock.MakeMinidumpHooks({});
        m_hw.LogLine(m_kernel.Boot(kCfg).is_ok() ? "[OS] Kernel online" : "[OS] Kernel degraded");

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
        using UiTree = api::user_interface::tree::UiTree;
        static_assert(Wave5PsramLayout::kBridgeSyncEnd + sizeof(UiTree) <=
                      SystemPsramWorkspace::kReservedMarginBytes);
        DesktopShell::AttachExternalUiTree(
            new (m_psram->reservedMargin.data() + Wave5PsramLayout::kBridgeSyncEnd) UiTree());
        auto* shell = new (m_psram->shellStorage.data()) DesktopShell();
        shell->SetSystemActionCallback(&TDeckOsRunner::OnSystemAction, this);
        m_liveCtx.hostCtx = this;
        m_liveCtx.persistSettings = &TDeckOsRunner::OnPersistSettings;
        m_liveCtx.wifiRssiMeasured = false; // The STA callback supplies a nominal RSSI.
        shell->BindLiveContext(&m_liveCtx);
        detail::LoadPersistedSettingsIntoShell(m_storageClock, *shell, m_liveCtx,
                                               m_hw.MonotonicMs());
        shell->Render(m_psram->FramebufferPixels());
        detail::DisplayPump first(shell->LastRenderedRegions());
        m_firstFrameOk =
            first.Present(m_storageClock.Arbiter(), m_storageClock.Spi2Slots().displaySlot,
                          m_display, m_psram->FramebufferPixels().data(), 10U);
        if (!m_firstFrameOk)
        {
            shell->MarkDirty();
        }
        m_periph.SetGpsBackupMode(!shell->NeedsGpsFix());
        m_periph.ConfigureLoraPowerMode(esp::LoraHardwarePowerMode::RxDutyCycle);
        return shell;
    }
    TDeckLiveServices* InitServices() noexcept
    {
        auto* services =
            new (m_svcBuf.data()) TDeckLiveServices(m_kernel, m_storageClock, *m_psram);
        services->SetFastbootLatchCallback(&TDeckOsRunner::OnFastbootLatch, this);
        const auto aRep =
            m_assembly.Initialize(m_kernel, m_storageClock, *services, *m_psram, m_liveCtx);
        const auto lRep = services->StartAll(static_cast<std::uint64_t>(m_hw.MonotonicMs()));
        const bool rOk = m_assembly.StartRadioCore1(m_kernel);
        m_hw.LogLine(
            (aRep.all18Bound && lRep.daemonsStarted == TDeckLiveServices::kDaemonCount && rOk)
                ? "[OS] Live services + 18 bindings + Core1 online"
                : "[OS] Live services partial");
        return services;
    }
    [[noreturn]] void RunMainLoop(DesktopShell& shell, TDeckLiveServices& services) noexcept
    {
        detail::FrameSchedule frame;
        for (;;)
        {
            const std::uint64_t nowMs = m_hw.MonotonicMs();
            m_hw.FeedWatchdog();
            (void)m_kernel.FeedCore0Watchdog(nowMs);
            (void)m_kernel.CheckWatchdogs(nowMs);
            const bool input =
                detail::PumpShellInputs(m_input, m_touch, m_gesture, services, shell, nowMs);
            if (input)
            {
                m_lastInputMs = nowMs;
            }
            const auto& br = m_battery.LastReading();
            const auto target = m_powerSup.Evaluate(pwr::PowerGovernorInputs{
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
            const bool ready = ApplyPowerTarget(shell, target, br);
            if (ready && !target.displaySleep)
            {
                if (frame.Present(shell, m_hw.MonotonicMs(), input, m_storageClock.Arbiter(),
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
            const auto after = m_hw.MonotonicMs();
            Background(shell, services, frame, after);
            if (ready && !frame.display.Pending())
            {
                detail::SleepOrIdle(m_powerSup, m_kernel, m_input, shell, target,
                                    m_hw.MonotonicMs());
            }
        }
    }
    void Background(DesktopShell& shell, TDeckLiveServices& services, detail::FrameSchedule& frame,
                    std::uint64_t nowMs) noexcept
    {
        if (frame.MaintenanceDue(nowMs))
        {
            if (m_powerSup.TryConfirmActiveOtaSlot({m_kernel.QueryStatus().core1Running,
                                                    m_storageClock.IsFlashMounted(), m_firstFrameOk,
                                                    m_display.TransferErrorCount(), nowMs}))
            {
                m_hw.LogLine("[OS] OTA slot confirmed healthy");
            }
            detail::PushLiveClockGnss(m_storageClock, services, shell);
        }
        if (frame.BatteryDue(nowMs))
        {
            const auto br = m_battery.Sample();
            shell.SetBatteryState(br.percent, br.charging);
        }
        if (frame.ServicesDue(nowMs))
        {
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
        m_powerSup.SetWakeLock(WakeLockFlag::UsbMsc, services.IsUsbMscActive());
    }
    bool ApplyPowerTarget(DesktopShell& shell, const pwr::PowerTargetState& t,
                          const esp::BatteryReading& br) noexcept
    {
        if (const auto cpu = detail::MapCpuFreq(t.targetCpuFreqMhz);
            m_power.CurrentFrequency() != cpu)
        {
            (void)m_power.SetCpuFrequency(cpu);
        }
        if (!detail::ApplyDisplaySleepState(m_storageClock, t.displaySleep,
                                            t.targetBacklightPercent, m_display, m_periph, m_input,
                                            m_gesture, shell))
        {
            return false;
        }
        if (!t.displaySleep && m_display.BacklightPercent() != t.targetBacklightPercent)
        {
            m_lastBacklightPercent = t.targetBacklightPercent;
            m_display.SetBacklightPercent(t.targetBacklightPercent);
        }
        if (const bool gpsBackup = !shell.NeedsGpsFix(); m_periph.IsGpsInBackup() != gpsBackup)
        {
            m_periph.SetGpsBackupMode(gpsBackup);
        }
        if (const auto lora = detail::MapLoraMode(t.loraMode); m_periph.LoraPowerMode() != lora)
        {
            (void)m_assembly.RadioAudio()->TryWithRadio(
                [&]() noexcept
                {
                    auto& bus = m_storageClock.Arbiter();
                    const auto lease = bus.AcquireBus(m_storageClock.Spi2Slots().radioSlot, 0U);
                    if (lease)
                    {
                        m_periph.ConfigureLoraPowerMode(lora);
                        (void)bus.ReleaseBus(lease->ticketId);
                    }
                });
        }
        const auto remTenths = static_cast<std::uint16_t>(t.estimatedRemainingMinutes / 6U);
        shell.SetPowerTelemetry({br.voltageMv, t.targetCpuFreqMhz, t.estimatedCurrentMa, remTenths,
                                 static_cast<std::uint8_t>(t.tier), t.targetBacklightPercent,
                                 static_cast<std::uint8_t>(t.loraMode), m_periph.IsGpsInBackup()});
        return true;
    }
    void EnterImmediateSleep() noexcept
    {
        if (!detail::ApplyDisplaySleepState(m_storageClock, true, m_lastBacklightPercent, m_display,
                                            m_periph, m_input, m_gesture, *m_shell))
        {
            return;
        }
        pwr::PowerTargetState st{pwr::PowerTier::ScreenOffLightSleep};
        st.displaySleep = st.enterLightSleep = true;
        st.lightSleepSliceMs = 60000U;
        (void)m_powerSup.TryEnterLightSleep(st, &m_kernel);
        (void)detail::ApplyDisplaySleepState(m_storageClock, false, m_lastBacklightPercent,
                                             m_display, m_periph, m_input, m_gesture, *m_shell);
        m_lastInputMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
    }
    static void OnPersistSettings(void* ctx, const LiveSettingsSnapshot& snap) noexcept
    {
        auto* s = static_cast<TDeckOsRunner*>(ctx);
        detail::SavePersistedSettingsSnapshot(s->m_storageClock, s->m_liveCtx, snap);
    }
    [[nodiscard]] static foundation::Status OnFastbootLatch(void* ctx, std::uint32_t) noexcept
    {
        auto* s = static_cast<TDeckOsRunner*>(ctx);
        bl::BootControlBlock bcb = bl::BootMetadataStore::DefaultControlBlock();
        (void)s->m_store.LoadControlBlock(bcb);
        bcb.request_mode = bl::BootRequestMode::Fastboot;
        return s->m_store.CommitControlBlock(bcb);
    }
    static void OnSystemAction(void* ctx, SystemAction action) noexcept
    {
        auto* s = static_cast<TDeckOsRunner*>(ctx);
        detail::DispatchShellSystemAction(action, s->m_storageClock, s->m_liveCtx, s->m_store,
                                          s->m_hw, [s]() noexcept { s->EnterImmediateSleep(); });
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
    DesktopShellLiveContext m_liveCtx{};
    TDeckRuntimeAssembly m_assembly{};
    DesktopShell* m_shell{nullptr};
    SystemPsramWorkspace* m_psram{nullptr};
    alignas(TDeckLiveServices) std::array<std::uint8_t, sizeof(TDeckLiveServices)> m_svcBuf{};
    std::uint64_t m_lastInputMs{};
    std::uint8_t m_lastBacklightPercent{65U};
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
