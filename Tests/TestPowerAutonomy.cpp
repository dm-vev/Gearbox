/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestPowerAutonomy.cpp
 *
 * Unit tests for power governor profiles, sleep transitions, and wake sources.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>

#include "../Applications/DesktopShell/src/DesktopShellPower.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/Esp32S3/BatteryAdcEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/PeripheralPowerEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Environment/PowerProfileService/PowerGovernor.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sx1262Driver.hpp"

namespace
{

using gbx::apps::desktop_shell::ActiveAppId;
using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::ShellPowerTelemetry;
using namespace gbx::bootloader::esp32s3;
using namespace gbx::environment::power_profile_service;
using namespace gbx::hardware::realizations;

int g_failures = 0;

void Expect(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        (void)std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

class FakeSx1262Bus final : public ISx1262Bus
{
public:
    gbx::foundation::Status Transfer(std::span<const std::uint8_t> tx,
                                     std::span<std::uint8_t> rx) noexcept override
    {
        m_lastTxLen = (tx.size() <= m_lastTx.size()) ? tx.size() : m_lastTx.size();
        for (std::size_t i = 0U; i < m_lastTxLen; ++i)
        {
            m_lastTx[i] = tx[i];
        }
        for (std::uint8_t& b : rx)
        {
            b = 0U;
        }
        return gbx::foundation::StatusCode::Ok;
    }
    [[nodiscard]] bool ReadBusy() const noexcept override { return false; }
    [[nodiscard]] bool ReadDio1() const noexcept override { return false; }
    void SetReset(bool asserted) noexcept override { (void)asserted; }
    void DelayUs(std::uint32_t microseconds) noexcept override { (void)microseconds; }

    std::array<std::uint8_t, 16U> m_lastTx{};
    std::size_t m_lastTxLen{0U};
};

#include "PowerTelemetryChecks.hpp"

void TestPowerControl() noexcept
{
    auto& pwr = PowerControlEsp32S3::Instance();
    pwr.ResetHostState();
    pwr.GateUnusedPeripherals();
    Expect(pwr.Stats().gatedPeripheralMask0 != 0U, "unused peripheral mask 0 gated");
    Expect(pwr.Stats().gatedPeripheralMask1 != 0U, "unused peripheral mask 1 gated");

    Expect(pwr.SetCpuFrequency(CpuFreqProfileMhz::Xtal40), "DFS to 40 MHz");
    Expect(pwr.CurrentFrequency() == CpuFreqProfileMhz::Xtal40, "freq is 40 MHz");
    Expect(pwr.SetCpuFrequency(CpuFreqProfileMhz::Pll80), "DFS to 80 MHz");
    Expect(pwr.SetCpuFrequency(CpuFreqProfileMhz::Pll160), "DFS to 160 MHz");
    Expect(pwr.SetCpuFrequency(CpuFreqProfileMhz::Pll240), "DFS to 240 MHz");
    Expect(pwr.Stats().dfsTransitions == 4U, "DFS transition counter == 4");

    const std::uint32_t wake = pwr.EnterLightSleep(5000U, 1ULL << 0U, 1ULL << 45U, true);
    Expect(wake != 0U, "light sleep returns deterministic wake cause");
    Expect(pwr.Stats().lightSleepEntries == 1U, "light sleep count == 1");
    Expect(pwr.Stats().totalLightSleepMs == 5000ULL, "light sleep duration == 5000 ms");
}

void TestBatteryAdc() noexcept
{
    Expect(BatteryAdcEsp32S3::VoltageMvToPercent(4250U) == 100U, "4250mV -> 100%");
    Expect(BatteryAdcEsp32S3::VoltageMvToPercent(4050U) == 85U, "4050mV -> 85%");
    Expect(BatteryAdcEsp32S3::VoltageMvToPercent(3900U) == 65U, "3900mV -> 65%");
    Expect(BatteryAdcEsp32S3::VoltageMvToPercent(3700U) == 25U, "3700mV -> 25%");
    Expect(BatteryAdcEsp32S3::VoltageMvToPercent(3450U) == 4U, "3450mV -> 4%");
    Expect(BatteryAdcEsp32S3::VoltageMvToPercent(3250U) == 0U, "3250mV -> 0%");

    auto& bat = BatteryAdcEsp32S3::Instance();
    bat.Init();
    bat.InjectHostSampleMv(4050U);
    const BatteryReading r0 = bat.Sample();
    Expect(r0.valid && r0.percent >= 70U, "initial battery valid");
    Expect(!r0.criticalShutdown, "not critical at 4050mV");

    bat.InjectHostSampleMv(4200U);
    const BatteryReading chg = bat.Sample();
    Expect(!chg.charging, "A high voltage alone cannot establish charging");

    // 3 consecutive critical samples required to trip criticalShutdown.
    bat.InjectHostSampleMv(3250U);
    const BatteryReading c1 = bat.Sample();
    const BatteryReading c2 = bat.Sample();
    const BatteryReading c3 = bat.Sample();
    Expect(!c1.criticalShutdown && !c2.criticalShutdown, "critical debounce < 3");
    Expect(c3.criticalShutdown, "critical trips on 3rd consecutive <= 3300mV");
}

void TestDisplayInputPeripheral() noexcept
{
    DisplaySt7789 disp;
    disp.Init();
    disp.SetBacklightPercent(65U);
    Expect(disp.BacklightPercent() == 65U, "backlight set 65%");
    disp.SetPanelIdleMode(true);
    Expect(disp.IsIdle8Color(), "idle 8-color enabled");
    disp.EnterSleep();
    Expect(disp.IsSleeping() && disp.BacklightPercent() == 0U, "display sleep zeroes BL");
    disp.ExitSleep(50U);
    Expect(!disp.IsSleeping() && disp.BacklightPercent() == 50U, "display wake restores BL");

    InputTDeck inp;
    inp.Init(true);
    inp.SetI2cPollIntervalMs(5U);
    Expect(inp.I2cPollIntervalMs() == 8U, "I2C poll clamped min 8ms");
    inp.SetI2cPollIntervalMs(999U);
    Expect(inp.I2cPollIntervalMs() == 500U, "I2C poll clamped max 500ms");
    inp.SetKeyboardBacklight(120U);
    Expect(inp.KeyboardBacklightLevel() == 120U, "keyboard BL updated");
    inp.SetI2cSuspended(true);
    Expect(inp.IsI2cSuspended(), "I2C suspended");

    PeripheralPowerEsp32S3 periph;
    periph.ResetHostState();
    const auto ubx = PeripheralPowerEsp32S3::BuildUbxRxmPmreqBackup();
    Expect(ubx[0] == 0xB5U && ubx[1] == 0x62U && ubx[2] == 0x02U && ubx[3] == 0x41U,
           "UBX-RXM-PMREQ header");
    Expect(ubx[10] == 0x02U && ubx[14] == 0x4DU && ubx[15] == 0x3BU, "UBX Fletcher-8 checksum");

    const auto gt = PeripheralPowerEsp32S3::BuildGt911SleepCommand();
    Expect(gt[0] == 0x80U && gt[1] == 0x40U && gt[2] == 0x05U, "GT911 sleep cmd");

    Expect(periph.SetGpsBackupMode(true), "GPS backup command");
    Expect(periph.IsGpsInBackup(), "GPS entered backup");
    periph.SetTouchSleep(true);
    Expect(periph.IsTouchSleeping(), "GT911 entered sleep");
    Expect(periph.ConfigureLoraPowerMode(LoraHardwarePowerMode::RxDutyCycle), "LoRa command");
    Expect(periph.LoraPowerMode() == LoraHardwarePowerMode::RxDutyCycle, "LoRa RxDutyCycle");
}

void TestSx1262PowerCommands() noexcept
{
    FakeSx1262Bus bus;
    Esp32S3Sx1262Driver drv{bus};
    Expect(drv.SetRegulatorMode(true).is_ok(), "SetRegulatorMode DC-DC");
    Expect(bus.m_lastTxLen == 2U && bus.m_lastTx[0] == 0x96U && bus.m_lastTx[1] == 0x01U,
           "DC-DC opcode payload");
    Expect(drv.SetRxGain(false).is_ok(), "SetRxGain power save");
    Expect(bus.m_lastTxLen == 4U && bus.m_lastTx[0] == 0x0DU && bus.m_lastTx[1] == 0x08U &&
               bus.m_lastTx[2] == 0xACU && bus.m_lastTx[3] == 0x94U,
           "RxGain 0x08AC=0x94");
    Expect(drv.SetRxDutyCycle(1024U, 30720U).is_ok(), "SetRxDutyCycle");
    Expect(bus.m_lastTxLen == 7U && bus.m_lastTx[0] == 0x94U, "RxDutyCycle opcode");
    Expect(drv.SetCadParams(2U, 22U, 10U, 0U, 1000U).is_ok(), "SetCadParams");
    Expect(drv.SetCad().is_ok(), "SetCad");
    Expect(drv.SetFallbackMode(0x20U).is_ok(), "SetFallbackMode STDBY_RC");
    Expect(!drv.SetFallbackMode(0x99U).is_ok(), "SetFallbackMode rejects invalid");
    Expect(drv.SetTxPowerAdaptive(44, 22, Sx1262RampTime::Ramp200us).is_ok(), "Adaptive TPC +11dB");
    Expect(bus.m_lastTx[0] == 0x8EU && bus.m_lastTx[1] == 10U, "SNR>=10dB clamps TX to 10dBm");
    Expect(drv.SetTxPowerAdaptive(24, 22, Sx1262RampTime::Ramp200us).is_ok(), "Adaptive TPC +6dB");
    Expect(bus.m_lastTx[1] == 14U, "SNR>=6dB clamps TX to 14dBm");
    Expect(drv.SetTxPowerAdaptive(8, 22, Sx1262RampTime::Ramp200us).is_ok(), "Adaptive TPC +2dB");
    Expect(bus.m_lastTx[1] == 17U, "SNR>=2dB clamps TX to 17dBm");
    Expect(drv.SetTxPowerAdaptive(-20, 22, Sx1262RampTime::Ramp200us).is_ok(), "Adaptive TPC weak");
    Expect(bus.m_lastTx[1] == 22U, "weak SNR uses maxAllowedDbm");
}

void TestPowerGovernor() noexcept
{
    PowerGovernor gov;
    const PowerTargetState act = gov.Evaluate(PowerGovernorInputs{1000ULL, 1000ULL});
    Expect(act.tier == PowerTier::Active, "tier Active at t=0");

    const PowerTargetState idle = gov.Evaluate(PowerGovernorInputs{5000ULL, 1000ULL});
    Expect(idle.tier == PowerTier::ReadingIdle && idle.targetCpuFreqMhz == 40U,
           "tier ReadingIdle drops to 40 MHz");
    Expect(idle.estimatedCurrentMa < act.estimatedCurrentMa, "ReadingIdle saves current vs Active");

    const PowerTargetState dim = gov.Evaluate(PowerGovernorInputs{25000ULL, 1000ULL});
    Expect(dim.tier == PowerTier::Dimmed && dim.displayIdle8Color &&
               dim.targetBacklightPercent == 12U,
           "tier Dimmed lowers BL and enables IDMON");

    const PowerTargetState slp = gov.Evaluate(PowerGovernorInputs{
        70000ULL, 1000ULL, PowerProfileKind::Normal, false, false, false, false, 3900U, 65U});
    Expect(slp.tier == PowerTier::ScreenOffLightSleep && slp.displaySleep && slp.enterLightSleep &&
               !slp.gpsEnabled,
           "tier ScreenOffLightSleep sleeps screen and GPS");
    Expect(slp.estimatedCurrentMa <= 5U, "LightSleep draw <= 5 mA");
    Expect(slp.estimatedRemainingMinutes >= 6000U, "LightSleep runtime >> 100h");

    const PowerTargetState deep =
        gov.Evaluate(PowerGovernorInputs{400000ULL, 1000ULL, PowerProfileKind::BatterySaver, false,
                                         false, false, false, 3700U, 25U, false});
    Expect(deep.tier == PowerTier::DeepStandby && deep.loraMode == GovernorLoraMode::WarmSleep,
           "BatterySaver enters DeepStandby WarmSleep");

    const PowerTargetState wake = gov.Evaluate(PowerGovernorInputs{401000ULL, 401000ULL});
    Expect(wake.tier == PowerTier::Active && gov.Stats().wakeTransitions == 1U,
           "wake transition tracked");

    const PowerTargetState autoEco =
        gov.Evaluate(PowerGovernorInputs{402000ULL, 402000ULL, PowerProfileKind::Normal, false,
                                         false, false, false, 3600U, 10U, false});
    Expect(autoEco.targetCpuFreqMhz == 160U && autoEco.targetBacklightPercent == 25U,
           "auto-BatterySaver <= 15%");

    const PowerTargetState crit =
        gov.Evaluate(PowerGovernorInputs{403000ULL, 403000ULL, PowerProfileKind::Normal, false,
                                         false, false, false, 3250U, 0U, false});
    Expect(!crit.criticalShutdown, "one voltage dip cannot bypass the ADC cutoff debounce");
    PowerGovernorInputs cutoff{};
    cutoff.batteryMv = 3250U;
    cutoff.batteryValid = true;
    cutoff.criticalBatteryShutdown = true;
    Expect(gov.Evaluate(cutoff).criticalShutdown, "confirmed cutoff shuts down");

    const PowerTargetState air =
        gov.Evaluate(PowerGovernorInputs{404000ULL, 404000ULL, PowerProfileKind::Airplane, false,
                                         false, true, false, 3980U, 78U, false});
    Expect(!air.gpsEnabled && !air.wifiAllowed && air.loraMode == GovernorLoraMode::Off,
           "Airplane keeps all radios off");

    const PowerTargetState chg =
        gov.Evaluate(PowerGovernorInputs{500000ULL, 404000ULL, PowerProfileKind::Normal, false,
                                         false, false, true, 4150U, 95U, false});
    Expect(!chg.enterLightSleep, "USB charging disables Light Sleep");
}

void TestLiveBatteryUpdates() noexcept
{
    gbx::apps::desktop_shell::DesktopShellLiveContext live{};
    DesktopShell shell{};
    std::array<std::uint16_t, DesktopShell::kFramebufferPixels> fb{};
    shell.BindLiveContext(&live);
    shell.Tick(1000ULL);
    shell.Render(fb);
    Expect(shell.StatusBar().m_batteryPercent == 0U && !shell.NeedsRender(1001ULL),
           "Live status starts without a battery sample");

    const auto percent = shell.BatteryPercent();
    shell.SetBatteryState(percent, false);
    Expect(shell.StatusBar().m_batteryPercent == percent && shell.NeedsRender(1002ULL),
           "First live sample replaces the placeholder even when it matches the demo value");
    shell.Render(fb);
    shell.SetBatteryState(percent, false);
    Expect(!shell.NeedsRender(1003ULL), "Repeated live sample stays clean");
}

void CheckHomeClock(DesktopShell& shell,
                    std::array<std::uint16_t, DesktopShell::kFramebufferPixels>& fb) noexcept
{
    gbx::apps::desktop_shell::LiveWallClockSnapshot wc{};
    wc.year = 2026U;
    wc.month = 12U;
    wc.day = 27U;
    wc.hour = 13U;
    wc.minute = 42U;
    wc.second = 10U;
    wc.synced = true;
    shell.SetLiveWallClock(wc);
    shell.SetBatteryState(78U, false);
    shell.Render(fb);
    Expect(!shell.NeedsRender(3050ULL), "clean after clock+battery render");
    wc.second = 11U;
    shell.SetLiveWallClock(wc);
    shell.SetBatteryState(78U, false);
    Expect(!shell.NeedsRender(3060ULL), "unchanged minute/battery stays clean on Home");
    wc.minute = 43U;
    shell.SetLiveWallClock(wc);
    Expect(shell.NeedsRender(3070ULL), "changed minute marks dirty");
}

void TestDesktopShellPowerHooks() noexcept
{
    auto shell = std::make_unique<DesktopShell>();
    auto fb = std::make_unique<std::array<std::uint16_t, DesktopShell::kFramebufferPixels>>();
    shell->Tick(1000ULL);
    Expect(shell->NeedsRender(1000ULL), "initially dirty");
    shell->Render(*fb);
    Expect(!shell->NeedsRender(1050ULL), "clean immediately after render");
    Expect(shell->NeedsRender(61000ULL), "dirty on status bar minute change");
    Expect(!shell->NeedsContinuousTick(), "home does not need continuous tick");
    Expect(!shell->NeedsGpsFix(), "home does not need GPS fix");

    shell->OpenApp(ActiveAppId::OfflineMaps, 2000ULL);
    Expect(shell->NeedsGpsFix(), "OfflineMaps needs GPS fix");
    Expect(!shell->NeedsContinuousTick(), "OfflineMaps does not need continuous tick");

    shell->OpenApp(ActiveAppId::Terminal, 2200ULL);
    Expect(shell->NeedsContinuousTick(), "Terminal requires continuous input polling");
    shell->ReturnHome();
    Expect(!shell->NeedsContinuousTick(), "Leaving Terminal releases continuous polling");
    shell->OpenApp(ActiveAppId::Emulators, 3000ULL);
    Expect(shell->NeedsContinuousTick(), "Emulators needs continuous tick");
    shell->Render(*fb);
    Expect(!shell->NeedsRender(3010ULL), "Emulators throttled <16ms");
    Expect(shell->NeedsRender(3016ULL), "Emulators renders >=16ms");
    shell->Tick(3016ULL);
    shell->Render(*fb);
    Expect(shell->LastRenderedDirtyRect().y == 24 && shell->LastRenderedDirtyRect().height == 190U,
           "Continuous tick renders body dirty rect only");

    // Spurious clock/battery updates with unchanged displayed values must not mark dirty.
    gbx::apps::desktop_shell::LiveWallClockSnapshot clk{2026U, 12U, 27U,  0U,  12U,
                                                        30U,   1U,  0ULL, true};
    shell->SetLiveWallClock(clk);
    shell->Render(*fb);
    Expect(!shell->NeedsRender(3020ULL), "Clean after clock render");
    clk.second = 2U;
    shell->SetLiveWallClock(clk);
    Expect(!shell->NeedsRender(3021ULL), "Unshown second change does not mark dirty");
    // Take the first reading only after the clock redraw has cleared the dirty region.
    shell->SetBatteryState(80U, false);
    Expect(shell->NeedsRender(3021ULL), "First battery sample marks dirty");
    shell->Render(*fb);
    shell->SetBatteryState(80U, false);
    Expect(!shell->NeedsRender(3022ULL), "Identical battery state does not mark dirty");
    shell->SetBatteryState(55U, true);
    Expect(shell->NeedsRender(3023ULL), "Changed battery state marks dirty");
    shell->Render(*fb);
    Expect(shell->LastRenderedDirtyRect().y == 0 && shell->LastRenderedDirtyRect().height == 24U,
           "Battery update dirties only 24px status header");

    ShellPowerTelemetry tel{3920U, 40U, 18U, 860U, 1U, 65U, 2U, true};
    shell->SetPowerTelemetry(tel);
    Expect(shell->NeedsRender(3041ULL), "telemetry change marks dirty");
    shell->Tick(3041ULL);
    shell->Render(*fb);
    shell->SetPowerTelemetry(tel);
    Expect(!shell->NeedsRender(3042ULL), "identical telemetry stays clean");

    shell->ReturnHome();
    CheckHomeClock(*shell, *fb);
    shell->OpenApp(ActiveAppId::NativeGames, 4000ULL);
    Expect(shell->NeedsContinuousTick(), "NativeGames needs continuous tick");
}

} // namespace

int main()
{
    TestPowerControl();
    TestBatteryAdc();
    TestDischargeFiltering();
    TestChargingEvidence();
    TestBacklightSteps();
    TestStandbyPolicy();
    TestLivePowerDisplay();
    TestDisplayInputPeripheral();
    TestSx1262PowerCommands();
    TestPowerGovernor();
    TestLiveBatteryUpdates();
    TestDesktopShellPowerHooks();
    if (g_failures != 0)
    {
        (void)std::fprintf(stderr, "TestPowerAutonomy FAILED (%d)\n", g_failures);
        return 1;
    }
    std::printf("TestPowerAutonomy OK\n");
    return 0;
}
