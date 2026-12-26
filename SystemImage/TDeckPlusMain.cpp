#include <array>
#include <cstdint>
#include <new>
#include <span>

#include "TDeckPlusCrypto.hpp"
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
#include "gbx/Environment/PowerProfileService/PowerGovernor.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"

namespace gbx::system_image
{
namespace
{

namespace bl = gbx::bootloader;
namespace esp = gbx::bootloader::esp32s3;
namespace pwr = gbx::environment::power_profile_service;
using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::ShellInputEvent;
using gbx::apps::desktop_shell::ShellKey;
using gbx::apps::desktop_shell::ShellPowerTelemetry;
using gbx::apps::desktop_shell::SystemAction;

alignas(16) std::array<std::uint16_t, DesktopShell::kFramebufferPixels> g_framebuffer{};
alignas(DesktopShell) std::array<std::uint8_t, sizeof(DesktopShell)> g_shellStorage{};
gbx::hardware::realizations::Esp32S3CryptoAccel g_cryptoAccel{};

const gbx::api::security::CryptoHardwareBackend g_cryptoBackend{
    detail::HwSha256Block, detail::HwAes256EncryptBlock, detail::HwTrngWord, &g_cryptoAccel};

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
        const bl::u32 psramBytes = esp::SocBringup::ProbeExternalPsramBytes();
        m_hw.LogLine(psramBytes > 0U ? "[OS] External PSRAM online" : "[OS] PSRAM probe: 0 B");
        if (g_cryptoAccel.Initialize().is_ok())
        {
            gbx::api::security::RegisterCryptoBackend(&g_cryptoBackend);
        }
        m_hw.LogLine("=== Gearbox6 OS (T-Deck Plus) Booted ===");
        m_flash.Init();
        m_display.Init();
        m_hw.LogLine("[OS] Display init");
        m_input.Init(true);
        ConfirmActiveOtaSlot();

        auto* shell = new (g_shellStorage.data()) DesktopShell();
        shell->SetSystemActionCallback(OnSystemAction, this);
        shell->Render(std::span<std::uint16_t>{g_framebuffer.data(), g_framebuffer.size()});
        m_display.BlitRgb565(g_framebuffer.data());
        m_hw.LogLine("[OS] First frame ok");

        m_periph.SetGpsBackupMode(true);
        m_periph.ConfigureLoraPowerMode(esp::LoraHardwarePowerMode::RxDutyCycle);
        m_hw.LogLine("[OS] Periph low-power ok");

        m_lastInputMs = static_cast<std::uint64_t>(m_hw.MonotonicMs());
        m_hw.LogLine("[OS] Entering main loop");
        RunMainLoop(*shell);
    }

private:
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
            m_display.ExitSleep(t.targetBacklightPercent);
            shell.MarkDirty();
        }
        if (!t.displaySleep)
        {
            if (m_display.BacklightPercent() != t.targetBacklightPercent)
            {
                m_display.SetBacklightPercent(t.targetBacklightPercent);
            }
            if (m_display.IsIdle8Color() != t.displayIdle8Color)
            {
                m_display.SetPanelIdleMode(t.displayIdle8Color);
            }
        }
        m_input.SetI2cPollIntervalMs(t.inputPollIntervalMs);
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
        m_hw.DelayUs(static_cast<bl::u32>(target.inputPollIntervalMs) * 1000U);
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

    void ConfirmActiveOtaSlot() noexcept
    {
        bl::BootOtaMetadata ota{};
        if (m_store.LoadOta(ota) && ota.confirm_active_slot().is_ok())
        {
            const bool ok = m_store.CommitOta(ota).is_ok();
            m_hw.LogLine(ok ? "[OS] OTA slot confirmed healthy" : "[OS] OTA confirm write failed");
        }
    }

    bool PumpInputs(DesktopShell& shell, std::uint64_t nowMs) noexcept
    {
        bool any = false;
        const bl::BootInputEvent ev = m_input.PollTrackball();
        if (ev.pressed)
        {
            ShellKey key = ShellKey::None;
            switch (ev.key)
            {
            case bl::BootInputKey::Up:
                key = ShellKey::Up;
                break;
            case bl::BootInputKey::Down:
                key = ShellKey::Down;
                break;
            case bl::BootInputKey::Left:
                key = ShellKey::Left;
                break;
            case bl::BootInputKey::Right:
                key = ShellKey::Right;
                break;
            case bl::BootInputKey::Click:
            case bl::BootInputKey::Enter:
                key = ShellKey::Enter;
                break;
            case bl::BootInputKey::Back:
                key = ShellKey::Back;
                break;
            default:
                break;
            }
            if (key != ShellKey::None)
            {
                shell.HandleInput(ShellInputEvent{key, '\0', true}, nowMs);
                any = true;
            }
        }
        bl::u8 ascii = 0U;
        if (m_input.PollRawAscii(ascii))
        {
            HandleRawAscii(shell, ascii, nowMs);
            any = true;
        }
        return any;
    }

    static void HandleRawAscii(DesktopShell& shell, bl::u8 ch, std::uint64_t nowMs) noexcept
    {
        if (ch == 0x08U || ch == 0x7FU)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Backspace, '\0', true}, nowMs);
        }
        else if (ch == 0x0DU || ch == 0x0AU)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Enter, '\0', true}, nowMs);
        }
        else if (ch == 0x1BU)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Back, '\0', true}, nowMs);
        }
        else if (ch == 0x09U)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Tab, '\0', true}, nowMs);
        }
        else if (ch >= 0x20U && ch < 0x7FU)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Char, static_cast<char>(ch), true}, nowMs);
        }
    }

    esp::HardwareBringup& m_hw;
    esp::PowerControlEsp32S3& m_power;
    esp::BatteryAdcEsp32S3& m_battery;
    esp::PeripheralPowerEsp32S3 m_periph{};
    esp::FlashStorage m_flash;
    esp::DisplaySt7789 m_display{};
    esp::InputTDeck m_input{};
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
