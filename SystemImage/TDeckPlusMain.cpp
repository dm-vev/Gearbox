/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project | SystemImage | TDeckPlusMain.cpp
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
#include "TDeckUsbDiag.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/BootStartup.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Devices/LilygoTDeckPlus/TDeckPlusBoardProfile.hpp"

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
        m_lastInputMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
        RunMainLoop(*m_shell, *services);
    }

private:
    void RebootToMode(bl::BootRequestMode m) noexcept
    {
        detail::RebootWithBcbMode(m_store, m_hw, m);
    }
    void InitHardwareKernel() noexcept
    {
        m_hw.DisableWatchdogs(), m_hw.ConfigureWatchdog(esp::board::kBootWatchdogTimeoutMs);
        m_hw.EnableSystimer(), m_hw.LatchBoardPower(), m_power.GateUnusedPeripherals();
        m_battery.Init(), m_powerSup.Initialize();
        m_hw.LogLine(gbx::devices::lilygo_tdeck_plus::TDeckPlusBoardProfile::BoardName());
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
        kCfg.bootNowMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
        kCfg.minidumpHooks = m_storageClock.MakeMinidumpHooks({});
        m_hw.LogLine(m_kernel.Boot(kCfg).is_ok() ? "[OS] Kernel online" : "[OS] Kernel degraded");
        // DisplaySt7789::Init() runs before SPI2 arbiter init so it never resets USR_MISO.
        m_display.SetBusYieldCallback(&TDeckStorageClock::ShouldDisplayYieldCallback,
                                      &m_storageClock);
        m_display.Init();
        m_input.Init(true);
        (void)m_touch.Init(m_input);
        detail::LogTouchBootStatus(m_hw, m_touch, m_input);
        m_flash.Init();
        StorageClockConfig sCfg{};
        sCfg.flashParkHooks = m_kernel.MakeFlashCoreParkHooks();
        sCfg.minidumpWriter = &m_kernel.Minidump();
        const StorageMountReport sRep = m_storageClock.MountAll(sCfg);
        m_hw.LogLine(sRep.flashMounted ? (sRep.flashFormatted ? "[OS] /flash online (fmt=1)"
                                                              : "[OS] /flash online (fmt=0)")
                                       : "[OS] /flash failed");
        m_hw.LogLine(sRep.sdMounted ? "[OS] /sd online" : "[OS] /sd absent");
    }
    DesktopShell* InitUiShell() noexcept
    {
        auto* shell = new (m_psram->shellStorage.data()) DesktopShell();
        shell->SetSystemActionCallback(&TDeckOsRunner::OnSystemAction, this);
        m_liveCtx.hostCtx = this, m_liveCtx.persistSettings = &TDeckOsRunner::OnPersistSettings;
        (void)m_liveCtx.bridgeStatus.endpoint.assign(kDefaultBridgeHost);
        shell->BindLiveContext(&m_liveCtx);
        detail::LoadPersistedSettingsIntoShell(m_storageClock, *shell, m_liveCtx,
                                               static_cast<std::uint64_t>(m_hw.MonotonicMs()));
        const bl::u64 t0 = esp::DisplaySt7789::ReadSystimerUs();
        shell->Render(m_psram->FramebufferPixels());
        const bl::u64 t1 = esp::DisplaySt7789::ReadSystimerUs();
        detail::ArbitratedDisplayBlit(
            m_storageClock, m_display,
            reinterpret_cast<const bl::u16*>(m_psram->framebuffer.data()));
        const bl::u64 t2 = esp::DisplaySt7789::ReadSystimerUs();
        detail::LogFrame0Timing(m_hw, t0, t1, t2);
        m_firstFrameOk = (m_display.LastDmaDiagnostics().timeoutCount == 0U);
        m_periph.SetGpsBackupMode(!shell->NeedsGpsFix());
        m_periph.ConfigureLoraPowerMode(esp::LoraHardwarePowerMode::RxDutyCycle);
        return shell;
    }

    TDeckLiveServices* InitServices() noexcept
    {
        auto* services =
            new (m_servicesStorage.data()) TDeckLiveServices(m_kernel, m_storageClock, *m_psram);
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
            detail::PollUsbDiagCommand(m_hw, m_touch, m_input, m_storageClock, m_assembly,
                                       m_liveCtx, shell);
            if (services.IsAudioStreamActive() || services.IsUsbMscActive() ||
                m_lastServiceMs == 0ULL || (nowMs - m_lastServiceMs) >= 20ULL)
            {
                const auto pVer = m_liveCtx.bridgeStatus.commsVersion;
                const auto pUn = m_liveCtx.sysStats.unreadNotifications;
                const bool pW = m_liveCtx.bridgeStatus.wifiConnected;
                const bool pB = m_liveCtx.bridgeStatus.bridgeConnected;
                m_lastServiceMs = nowMs, services.TickAll(nowMs), m_assembly.TickCore0(nowMs);
                if (pVer != m_liveCtx.bridgeStatus.commsVersion ||
                    pW != m_liveCtx.bridgeStatus.wifiConnected ||
                    pB != m_liveCtx.bridgeStatus.bridgeConnected ||
                    pUn != m_liveCtx.sysStats.unreadNotifications)
                    shell.MarkDirty();
            }
            m_powerSup.SetWakeLock(WakeLockFlag::WifiBurst, services.IsWifiBurstActive());
            m_powerSup.SetWakeLock(WakeLockFlag::AudioStream, services.IsAudioStreamActive());
            m_powerSup.SetWakeLock(WakeLockFlag::UsbMsc, services.IsUsbMscActive() ||
                                                             detail::IsUsbSerialHostActive(nowMs));
            const esp::BatteryReading& br = m_battery.LastReading();
            const pwr::PowerTargetState target = m_powerSup.Evaluate(
                {nowMs, m_lastInputMs, detail::MapProfile(shell.ActiveProfile()),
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
            if (!TickRender(shell, services, target, nowMs) && !shell.IsAnimating() &&
                !shell.NeedsRender(nowMs))
            {
                SleepOrIdle(target);
            }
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
        if (detail::PumpShellInputs(m_input, m_touch, m_gesture, services, shell, nowMs))
        {
            m_lastInputMs = nowMs;
            if (const auto turbo = detail::MapCpuFreq(240U); m_power.CurrentFrequency() != turbo)
            {
                (void)m_power.SetCpuFrequency(turbo);
            }
        }
    }
    bool TickRender(DesktopShell& shell, TDeckLiveServices& services,
                    const pwr::PowerTargetState& target, std::uint64_t nowMs) noexcept
    {
        services.SetGpsInBackup(m_periph.IsGpsInBackup());
        if ((nowMs - m_lastLivePushMs) >= 1000ULL || m_lastLivePushMs == 0ULL)
        {
            m_lastLivePushMs = nowMs;
            detail::PushLiveClockGnss(m_storageClock, services, shell);
        }
        const std::uint64_t tickNowMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
        if (shell.IsAnimating() || shell.NeedsContinuousTick() ||
            (tickNowMs - m_lastTickMs) >= 1000ULL)
        {
            m_lastTickMs = tickNowMs;
            shell.Tick(tickNowMs);
        }
        if (!target.displaySleep && shell.NeedsRender(tickNowMs))
        {
            shell.Render(m_psram->FramebufferPixels());
            if (auto* osSvc = m_assembly.OsServices())
                osSvc->CompositeOverlay(m_psram->FramebufferPixels(), tickNowMs);
            detail::ArbitratedDisplayBlit(
                m_storageClock, m_display,
                reinterpret_cast<const bl::u16*>(m_psram->framebuffer.data()));
            return true;
        }
        return false;
    }
    void ApplyPowerTarget(DesktopShell& shell, const pwr::PowerTargetState& t,
                          const esp::BatteryReading& br) noexcept
    {
        m_lastBacklightPercent = detail::ApplyHardwarePowerTarget(
            shell, t, br, m_power, m_display, m_periph, detail::MapCpuFreq(t.targetCpuFreqMhz),
            detail::MapLoraMode(t.loraMode),
            [&]() noexcept
            {
                detail::ApplyDisplaySleepState(t.displaySleep, t.targetBacklightPercent, m_display,
                                               m_periph, m_input, m_gesture, shell,
                                               t.enterLightSleep);
            },
            m_lastBacklightPercent);
    }
    void SleepOrIdle(const pwr::PowerTargetState& target) noexcept
    {
        if (m_powerSup.IsSleepInhibited() || !target.enterLightSleep ||
            target.lightSleepSliceMs == 0U)
        {
            const auto raw = static_cast<bl::u32>(target.inputPollIntervalMs);
            const bl::u32 budgetMs = (target.tier == pwr::PowerTier::Active && raw > 8U) ? 8U : raw;
            for (bl::u32 i = 0U;
                 i < budgetMs && !m_input.HasAnyTrackballActivity() && !m_touch.HasIrqActivity();
                 ++i)
            {
                m_hw.DelayUs(1000U);
            }
            return;
        }
        (void)m_powerSup.TryEnterLightSleep(target, &m_kernel);
    }
    void EnterImmediateSleep() noexcept
    {
        detail::ApplyDisplaySleepState(true, m_lastBacklightPercent, m_display, m_periph, m_input,
                                       m_gesture, *m_shell, true);
        pwr::PowerTargetState st{pwr::PowerTier::ScreenOffLightSleep};
        st.displaySleep = st.enterLightSleep = true;
        st.lightSleepSliceMs = 60000U;
        (void)m_powerSup.TryEnterLightSleep(st, &m_kernel);
        detail::ApplyDisplaySleepState(false, m_lastBacklightPercent, m_display, m_periph, m_input,
                                       m_gesture, *m_shell, true);
        m_lastInputMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
    }
    static void OnPersistSettings(void* ctx, const LiveSettingsSnapshot& snap) noexcept
    {
        auto* s = static_cast<TDeckOsRunner*>(ctx);
        detail::SavePersistedSettingsSnapshot(s->m_storageClock, &s->m_liveCtx, snap);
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
    alignas(
        TDeckLiveServices) std::array<std::uint8_t, sizeof(TDeckLiveServices)> m_servicesStorage{};
    std::uint64_t m_lastInputMs{0ULL}, m_lastBatterySampleMs{0ULL}, m_lastTickMs{0ULL};
    std::uint64_t m_lastLivePushMs{0ULL}, m_lastServiceMs{0ULL};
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
