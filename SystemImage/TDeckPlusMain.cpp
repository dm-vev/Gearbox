/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  System Image — LilyGO T-Deck Plus Integration | Module: gbx_tdeck_os
 * File:   TDeckPlusMain.cpp — Production ESP32-S3 boot & 60 FPS main loop.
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
            detail::RebootWithBcbMode(m_store, m_hw, bl::BootRequestMode::Recovery);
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
        m_firstFrameOk = detail::ArbitratedDisplayBlit(
            m_storageClock, m_display,
            reinterpret_cast<const bl::u16*>(m_psram->framebuffer.data()));
        m_periph.SetGpsBackupMode(!shell->NeedsGpsFix());
        detail::ApplyRadioPower(m_storageClock, m_periph, esp::LoraHardwarePowerMode::RxDutyCycle);
        return shell;
    }
    TDeckLiveServices* InitServices() noexcept
    {
        auto* services =
            new (m_svcBuf.data()) TDeckLiveServices(m_kernel, m_storageClock, *m_psram);
        m_shell->SetInputLayout(
            api::input::KeyboardLayout::is_russian(services->Ime().ActiveLayout()));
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
            UpdateBatteryInputs(shell, services, nowMs);
            services.TickAll(nowMs);
            m_assembly.TickCore0(nowMs);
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
            detail::UpdateKeyboardLight(m_input, services, shell, target.targetKeyboardBacklight,
                                        nowMs);
            ApplyPowerTarget(shell, target, br);
            TickRender(shell, services, target, nowMs);
            SleepOrIdle(shell, target, nowMs);
        }
    }

    void BoostCpu240() noexcept
    {
        if (m_power.CurrentFrequency() != esp::CpuFreqProfileMhz::Pll240)
        {
            (void)m_power.SetCpuFrequency(esp::CpuFreqProfileMhz::Pll240);
        }
    }
    void UpdateBatteryInputs(DesktopShell& shell, TDeckLiveServices& services,
                             std::uint64_t nowMs) noexcept
    {
        if ((nowMs - m_lastBatterySampleMs) >= 2000ULL || m_lastBatterySampleMs == 0ULL)
        {
            m_lastBatterySampleMs = nowMs;
            const esp::BatteryReading br = m_battery.Sample();
            shell.SetBatteryState(br.percent, br.charging);
        }
        if (detail::PumpShellInputs(m_input, m_touch, m_keyboard, services, shell, nowMs))
        {
            m_lastInputMs = nowMs;
            BoostCpu240();
        }
    }
    void TickRender(DesktopShell& shell, TDeckLiveServices& services,
                    const pwr::PowerTargetState& target, std::uint64_t nowMs) noexcept
    {
        if ((nowMs - m_lastLivePushMs) >= 1000ULL || m_lastLivePushMs == 0ULL)
        {
            m_lastLivePushMs = nowMs;
            detail::PushLiveClockGnss(m_storageClock, services, shell);
        }
        if (shell.IsAnimating() || shell.NeedsContinuousTick() || (nowMs - m_lastTickMs) >= 1000ULL)
        {
            m_lastTickMs = nowMs;
            shell.Tick(nowMs);
        }
        if (!target.displaySleep && shell.NeedsRender(nowMs))
        {
            if (m_lastInputMs == nowMs || shell.IsAnimating() || shell.NeedsContinuousTick())
            {
                BoostCpu240();
            }
            shell.Render(m_psram->FramebufferPixels());
            if (!detail::BlitShellDirtyRegion(
                    m_storageClock, m_display,
                    reinterpret_cast<const bl::u16*>(m_psram->framebuffer.data()),
                    shell.LastRenderedDirtyRect()))
            {
                shell.MarkDirty();
            }
        }
    }
    void ApplyPowerTarget(DesktopShell& shell, const pwr::PowerTargetState& t,
                          const esp::BatteryReading& br) noexcept
    {
        if (const auto cpu = detail::MapCpuFreq(t.targetCpuFreqMhz);
            m_power.CurrentFrequency() != cpu)
        {
            (void)m_power.SetCpuFrequency(cpu);
        }
        detail::ApplyDisplaySleepState(m_storageClock, t.displaySleep, t.targetBacklightPercent,
                                       m_display, m_periph, m_input, m_touch, m_keyboard, shell);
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
            detail::ApplyRadioPower(m_storageClock, m_periph, lora);
        }
        const auto remTenths = static_cast<std::uint16_t>(t.estimatedRemainingMinutes / 6U);
        shell.SetPowerTelemetry({br.voltageMv, t.targetCpuFreqMhz, t.estimatedCurrentMa, remTenths,
                                 static_cast<std::uint8_t>(t.tier), t.targetBacklightPercent,
                                 static_cast<std::uint8_t>(t.loraMode), m_periph.IsGpsInBackup()});
    }
    void SleepOrIdle(const DesktopShell& shell, const pwr::PowerTargetState& target,
                     std::uint64_t nowMs) noexcept
    {
        if (shell.IsAnimating() || shell.NeedsContinuousTick() || shell.NeedsRender(nowMs))
        {
            return;
        }
        if (target.enterLightSleep && target.lightSleepSliceMs > 0U &&
            !m_powerSup.IsSleepInhibited())
        {
            const auto wake = m_powerSup.TryEnterLightSleep(target, &m_kernel);
            m_keyboard.wakeOnly =
                (wake & esp::regs::kRtcWakeGpio) && !m_hw.ReadGpio(esp::regs::kPinLoraDio1);
            return;
        }
        detail::IdleUntilInput(m_input, m_hw, target.inputPollIntervalMs);
    }
    void EnterImmediateSleep() noexcept
    {
        detail::ApplyDisplaySleepState(m_storageClock, true, m_lastBacklightPercent, m_display,
                                       m_periph, m_input, m_touch, m_keyboard, *m_shell);
        pwr::PowerTargetState st{pwr::PowerTier::ScreenOffLightSleep};
        st.displaySleep = st.enterLightSleep = true;
        st.lightSleepSliceMs = 60000U;
        (void)m_powerSup.TryEnterLightSleep(st, &m_kernel);
        detail::ApplyDisplaySleepState(m_storageClock, false, m_lastBacklightPercent, m_display,
                                       m_periph, m_input, m_touch, m_keyboard, *m_shell);
        m_lastInputMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
    }
    static void OnPersistSettings(void* ctx, const LiveSettingsSnapshot& snap) noexcept
    {
        auto* s = static_cast<TDeckOsRunner*>(ctx);
        s->m_liveCtx.settingsSaved =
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
    detail::TDeckKeyboardState m_keyboard{};
    bl::BootMetadataStore m_store;
    TDeckKernelRuntime m_kernel{};
    TDeckStorageClock m_storageClock;
    TDeckPowerSupervisor m_powerSup;
    DesktopShellLiveContext m_liveCtx{};
    TDeckRuntimeAssembly m_assembly{};
    DesktopShell* m_shell{nullptr};
    SystemPsramWorkspace* m_psram{nullptr};
    alignas(TDeckLiveServices) std::array<std::uint8_t, sizeof(TDeckLiveServices)> m_svcBuf{};
    std::uint64_t m_lastInputMs{0ULL}, m_lastBatterySampleMs{0ULL}, m_lastTickMs{0ULL},
        m_lastLivePushMs{0ULL};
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
