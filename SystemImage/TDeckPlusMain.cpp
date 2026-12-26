#include <array>
#include <cstdint>
#include <new>
#include <span>

#include "TDeckPlusCrypto.hpp"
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
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Bootloader/Esp32S3/TouchGt911.hpp"
#include "gbx/Environment/PowerProfileService/PowerGovernor.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"

namespace gbx::system_image
{
namespace
{

namespace bl = gbx::bootloader;
namespace esp = gbx::bootloader::esp32s3;
namespace pwr = gbx::environment::power_profile_service;
using namespace gbx::apps::desktop_shell;

alignas(16) std::array<std::uint16_t, DesktopShell::kFramebufferPixels> g_framebuffer{};
alignas(DesktopShell) std::array<std::uint8_t, sizeof(DesktopShell)> g_shellStorage{};
gbx::hardware::realizations::Esp32S3CryptoAccel g_cryptoAccel{};

const gbx::api::security::CryptoHardwareBackend g_cryptoBackend{
    detail::HwSha256Block, detail::HwAes256EncryptBlock, detail::HwTrngWord, &g_cryptoAccel};

[[nodiscard]] ShellKey MapBootInputKey(bl::BootInputKey k) noexcept
{
    constexpr std::array<ShellKey, 8> kMap{
        ShellKey::None,  ShellKey::Up,    ShellKey::Down,  ShellKey::Left,
        ShellKey::Right, ShellKey::Enter, ShellKey::Enter, ShellKey::Back,
    };
    const auto idx = static_cast<std::size_t>(k);
    return (idx < kMap.size()) ? kMap[idx] : ShellKey::None;
}

class TDeckOsRunner
{
public:
    TDeckOsRunner() noexcept
        : m_hw(esp::HardwareBringup::Instance())
        , m_power(esp::PowerControlEsp32S3::Instance())
        , m_battery(esp::BatteryAdcEsp32S3::Instance())
        , m_flash(true)
        , m_store(m_flash)
    {
    }

    [[noreturn]] void Run() noexcept
    {
        m_hw.DisableWatchdogs();
        m_hw.ConfigureWatchdog(esp::board::kBootWatchdogTimeoutMs);
        m_hw.EnableSystimer();
        m_hw.LatchBoardPower();
        m_power.GateUnusedPeripherals();
        m_battery.Init();
        if (!esp::SocBringup::ConfigureCpuPll240Mhz())
        {
            m_hw.LogLine("[OS] Warning: PLL 240MHz setup failed");
        }
        m_hw.LogLine(esp::SocBringup::ProbeExternalPsramBytes() > 0U ? "[OS] External PSRAM online"
                                                                     : "[OS] PSRAM probe: 0 B");
        if (g_cryptoAccel.Initialize().is_ok())
        {
            gbx::api::security::RegisterCryptoBackend(&g_cryptoBackend);
        }
        m_hw.LogLine("=== Gearbox6 OS (T-Deck Plus) Booted ===");
        m_flash.Init();
        m_display.Init();
        m_hw.LogLine("[OS] Display init");
        m_input.Init(true);
        m_hw.LogLine(m_touch.Init(m_input) ? "[OS] Touch GT911 online"
                                           : "[OS] Touch GT911 not detected");
        bl::BootOtaMetadata ota{};
        if (m_store.LoadOta(ota) && ota.confirm_active_slot().is_ok())
        {
            m_hw.LogLine(m_store.CommitOta(ota).is_ok() ? "[OS] OTA slot confirmed healthy"
                                                        : "[OS] OTA confirm write failed");
        }

        auto* shell = new (g_shellStorage.data()) DesktopShell();
        shell->SetSystemActionCallback(OnSystemAction, this);
        const bl::u32 t0 = m_hw.MonotonicMs();
        shell->Render(std::span<std::uint16_t>{g_framebuffer.data(), g_framebuffer.size()});
        const bl::u32 t1 = m_hw.MonotonicMs();
        m_display.BlitRgb565(g_framebuffer.data());
        LogDmaDiag("[OS] First frame ok", m_hw.MonotonicMs() - t1, t1 - t0);
        m_periph.SetGpsBackupMode(true);
        m_periph.ConfigureLoraPowerMode(esp::LoraHardwarePowerMode::RxDutyCycle);
        const auto p0 = esp::DisplaySt7789::ReadSystimerUs();
        (void)m_display.BlitRectDma(g_framebuffer.data(), 0u, 0u, 79u, 31u);
        LogDmaDiag("[OS] Partial blit us",
                   static_cast<bl::u32>(esp::DisplaySt7789::ReadSystimerUs() - p0), 0u);
        m_lastInputMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
        m_hw.LogLine("[OS] Periph low-power ok; entering main loop");
        RunMainLoop(*shell);
    }

private:
    void LogDmaDiag(const char* prefix, bl::u32 blitVal, bl::u32 rMs) noexcept
    {
        const esp::DmaBlitDiagnostics& d = m_display.LastDmaDiagnostics();
        bl::TextBuffer<128> log{prefix};
        log.Append(rMs > 0u ? " (r=" : " (v=");
        if (rMs > 0u)
        {
            log.AppendUint(rMs);
            log.Append(",b=");
        }
        log.AppendUint(blitVal);
        log.Append(",se=");
        log.AppendHex(d.spiErrFlags, false, true, 1);
        log.Append(",ge=");
        log.AppendHex(d.gdmaErrFlags, false, true, 1);
        log.Append(",pre=");
        log.AppendUint(d.prefetchSpinsMax);
        log.Append(",to=");
        log.AppendUint(d.timeoutCount);
        log.Append(")");
        m_hw.LogLine(log.View());
    }
    [[noreturn]] void RunMainLoop(DesktopShell& shell) noexcept
    {
        for (;;)
        {
            m_hw.FeedWatchdog();
            const std::uint64_t nowMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
            if ((nowMs - m_lastBatterySampleMs) >= 2000ULL || m_lastBatterySampleMs == 0ULL)
            {
                m_lastBatterySampleMs = nowMs;
                const esp::BatteryReading br = m_battery.Sample();
                shell.SetBatteryState(br.percent, br.charging);
            }
            const bool hadInput = PumpInputs(shell, nowMs);
            if (hadInput)
            {
                m_lastInputMs = nowMs;
            }
            const esp::BatteryReading& br = m_battery.LastReading();
            const pwr::PowerTargetState target = m_governor.Evaluate(pwr::PowerGovernorInputs{
                nowMs, m_lastInputMs, detail::MapProfile(shell.ActiveProfile()),
                shell.IsAnimating(), shell.NeedsContinuousTick(), shell.NeedsGpsFix(), br.charging,
                br.voltageMv, br.percent, br.criticalShutdown});
            if (br.valid && target.criticalShutdown)
            {
                m_hw.PowerOff();
                for (;;)
                {
                }
            }
            ApplyPowerTarget(shell, target, br);
            if (hadInput || shell.IsAnimating() || shell.NeedsContinuousTick() ||
                (nowMs - m_lastTickMs) >= 1000ULL)
            {
                m_lastTickMs = nowMs;
                shell.Tick(nowMs);
            }
            if (!target.displaySleep && shell.NeedsRender(nowMs))
            {
                shell.Render(std::span<std::uint16_t>{g_framebuffer.data(), g_framebuffer.size()});
                m_display.BlitRgb565(g_framebuffer.data());
            }
            SleepOrIdle(target);
        }
    }

    void ApplyPowerTarget(DesktopShell& shell, const pwr::PowerTargetState& t,
                          const esp::BatteryReading& br) noexcept
    {
        const esp::CpuFreqProfileMhz cpu = detail::MapCpuFreq(t.targetCpuFreqMhz);
        if (m_power.CurrentFrequency() != cpu)
        {
            (void)m_power.SetCpuFrequency(cpu);
        }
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
        {
            m_display.SetBacklightPercent(t.targetBacklightPercent);
        }
        if (!t.displaySleep && m_display.IsIdle8Color() != t.displayIdle8Color)
        {
            m_display.SetPanelIdleMode(t.displayIdle8Color);
        }
        m_input.SetI2cPollIntervalMs(
            (t.tier == pwr::PowerTier::Active) ? 8U : static_cast<bl::u32>(t.inputPollIntervalMs));
        if (m_input.KeyboardBacklightLevel() != t.targetKeyboardBacklight)
        {
            m_input.SetKeyboardBacklight(t.targetKeyboardBacklight);
        }
        if (m_periph.IsGpsInBackup() != (!t.gpsEnabled))
        {
            m_periph.SetGpsBackupMode(!t.gpsEnabled);
        }
        const esp::LoraHardwarePowerMode lora = detail::MapLoraMode(t.loraMode);
        if (m_periph.LoraPowerMode() != lora)
        {
            m_periph.ConfigureLoraPowerMode(lora);
        }
        const auto remTenths = static_cast<std::uint16_t>(t.estimatedRemainingMinutes / 6U);
        shell.SetPowerTelemetry(
            ShellPowerTelemetry{br.voltageMv, t.targetCpuFreqMhz, t.estimatedCurrentMa, remTenths,
                                static_cast<std::uint8_t>(t.tier), t.targetBacklightPercent,
                                static_cast<std::uint8_t>(t.loraMode), m_periph.IsGpsInBackup()});
    }

    void SleepOrIdle(const pwr::PowerTargetState& target) noexcept
    {
        if (target.enterLightSleep && target.lightSleepSliceMs > 0U)
        {
            const std::uint64_t lowMask = 1ULL << esp::regs::kPinTrackballClick;
            const std::uint64_t highMask = 1ULL << esp::regs::kPinLoraDio1;
            const bool holdRail = (target.tier != pwr::PowerTier::DeepStandby);
            (void)m_power.EnterLightSleep(target.lightSleepSliceMs, lowMask, highMask, holdRail);
            return;
        }
        const bl::u32 rawBudget = static_cast<bl::u32>(target.inputPollIntervalMs);
        const bl::u32 budgetMs =
            (target.tier == pwr::PowerTier::Active && rawBudget > 8U) ? 8U : rawBudget;
        for (bl::u32 i = 0U; i < budgetMs && !m_input.HasAnyTrackballActivity(); ++i)
        {
            m_hw.DelayUs(1000U);
        }
    }

    static void OnSystemAction(void* ctx, SystemAction action) noexcept
    {
        auto* self = static_cast<TDeckOsRunner*>(ctx);
        if (action == SystemAction::PowerOff)
        {
            self->m_hw.PowerOff();
            return;
        }
        bl::BootControlBlock bcb{};
        if (!self->m_store.LoadControlBlock(bcb))
        {
            bcb = bl::BootMetadataStore::DefaultControlBlock();
        }
        bcb.request_mode = (action == SystemAction::RebootFastboot) ? bl::BootRequestMode::Fastboot
                                                                    : bl::BootRequestMode::Recovery;
        if (!self->m_store.CommitControlBlock(bcb).is_ok())
        {
            self->m_hw.LogLine("[OS] Warning: failed to persist reboot mode");
        }
        self->m_hw.Reboot();
    }

    bool PumpInputs(DesktopShell& shell, std::uint64_t nowMs) noexcept
    {
        bool any = false;
        const bl::BootInputEvent ev = m_input.PollTrackball();
        if (ev.pressed)
        {
            if (const ShellKey key = MapBootInputKey(ev.key); key != ShellKey::None)
            {
                shell.HandleInput(ShellInputEvent{key, '\0', true}, nowMs);
                any = true;
            }
        }
        bl::u8 ascii = 0U;
        if (m_input.PollRawAscii(ascii))
        {
            const ShellKey key = (ascii == 0x08U || ascii == 0x7FU)   ? ShellKey::Backspace
                                 : (ascii == 0x0DU || ascii == 0x0AU) ? ShellKey::Enter
                                 : (ascii == 0x1BU)                   ? ShellKey::Back
                                 : (ascii == 0x09U)                   ? ShellKey::Tab
                                 : (ascii >= 0x20U && ascii < 0x7FU)  ? ShellKey::Char
                                                                      : ShellKey::None;
            if (key != ShellKey::None)
            {
                const char ch = (key == ShellKey::Char) ? static_cast<char>(ascii) : '\0';
                shell.HandleInput(ShellInputEvent{key, ch, true}, nowMs);
            }
            any = true;
        }
        esp::TouchRawSample raw{};
        if (m_touch.Poll(m_input, static_cast<bl::u32>(nowMs), raw))
        {
            const auto g = m_gesture.Update({raw.touched, raw.x, raw.y, nowMs});
            if (g.kind != gbx::api::input::TouchGestureKind::None)
            {
                shell.HandleTouchGesture(g, nowMs);
            }
            any = true;
        }
        return any;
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
    pwr::PowerGovernor m_governor{};
    std::uint64_t m_lastInputMs{0ULL};
    std::uint64_t m_lastBatterySampleMs{0ULL};
    std::uint64_t m_lastTickMs{0ULL};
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
    auto* runner =
        new (gbx::system_image::g_runnerStorage.data()) gbx::system_image::TDeckOsRunner();
    runner->Run();
}
