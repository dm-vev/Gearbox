// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// Layer: Verification. Synthetic T-Deck power traces for TestPowerAutonomy.
#pragma once

BatteryReading FeedBattery(BatteryAdcEsp32S3& adc, std::uint16_t mv, unsigned samples = 1U) noexcept
{
    adc.InjectHostSampleMv(mv);
    while (samples--)
        (void)adc.Sample();
    return adc.LastReading();
}

void TestDischargeFiltering() noexcept
{
    BatteryAdcEsp32S3 adc;
    Expect(!adc.Sample().valid, "no injected sample is unknown");
    Expect(adc.VoltageMvToPercent(3775U) == 40U, "LiPo plateau interpolates");
    Expect(adc.VoltageMvToPercent(3500U) == 6U, "LiPo knee interpolates");
    Expect(!FeedBattery(adc, 0).valid && !FeedBattery(adc, 4601).valid &&
               !adc.LastReading().percent,
           "invalid samples never become fabricated charge");
    Expect(FeedBattery(adc, 3625U).lowWarning, "15 percent enters low warning");
    Expect(FeedBattery(adc, 3640U, 20).lowWarning, "16 percent holds low warning");
    Expect(!FeedBattery(adc, 3660U, 20).lowWarning, "18 percent releases warning");
    Expect(FeedBattery(adc, 3475U, 20).criticalWarning, "5 percent enters critical");
    Expect(FeedBattery(adc, 3510U, 20).criticalWarning, "critical stays latched at 6 percent");
    Expect(!FeedBattery(adc, 3560U, 20).criticalWarning, "8 percent releases critical");
    Expect(!FeedBattery(adc, 3290U, 2).criticalShutdown && !FeedBattery(adc, 100U).valid &&
               !FeedBattery(adc, 3300U, 2).criticalShutdown,
           "invalid sample breaks cutoff streak");
    Expect(FeedBattery(adc, 3300U).criticalShutdown, "cutoff includes exactly 3300 mV");
    adc.ResetHostState();
    Expect(FeedBattery(adc, 3750U).percent == 35U && FeedBattery(adc, 3757U, 16).percent == 35U,
           "one-point rebound is suppressed while discharging");
}

void TestChargingEvidence() noexcept
{
    BatteryAdcEsp32S3 adc;
    Expect(!FeedBattery(adc, 4200, 8).charging, "resting full cell is not charging");
    adc.ResetHostState();
    adc.SetHostUsbPresent(true);
    Expect(FeedBattery(adc, 3750).charging && adc.LastReading().usbPresent,
           "live host while depleted");
    adc.SetHostUsbPresent(false);
    Expect(!FeedBattery(adc, 3750).charging, "USB detachment clears charge");
    Expect(!FeedBattery(adc, 3790, 6).charging, "a single rebound and plateau are insufficient");
    adc.ResetHostState();
    for (std::uint16_t mv : std::array<std::uint16_t, 4>{3700, 3710, 3720, 3730})
        (void)FeedBattery(adc, mv);
    Expect(adc.LastReading().charging && !adc.LastReading().usbPresent,
           "sustained rise without SOF indicates a charge-only adapter");
    Expect(!FeedBattery(adc, 3730, 10).charging, "stale rise evidence expires");
    adc.ResetHostState();
    (void)FeedBattery(adc, 3250);
    Expect(FeedBattery(adc, 3280, 2).criticalShutdown, "low voltage rebound cannot hide cutoff");
    adc.SetHostUsbPresent(true);
    Expect(!FeedBattery(adc, 3250, 4).criticalShutdown, "external power clears cutoff streak");
    adc.SetHostUsbPresent(false);
    Expect(!FeedBattery(adc, 3250, 2).criticalShutdown, "fresh evidence required after detachment");
}

void TestBacklightSteps() noexcept
{
    using Panel = DisplaySt7789;
    Expect(Panel::BacklightLevel(0) == 0 && Panel::BacklightLevel(101) == 16, "off and saturation");
    for (std::uint8_t level = 1; level <= 16; ++level)
    {
        Expect(Panel::BacklightLevel(static_cast<std::uint8_t>(level * 100U / 16U)) == level,
               "all sixteen current steps are reachable");
        for (std::uint8_t previous = 0; previous <= 16; ++previous)
        {
            const auto pulses = Panel::BacklightPulses(previous, level);
            Expect(pulses < 16 && (16U + previous - pulses) % 16U == level % 16U,
                   "cyclic decrement");
        }
        Expect(Panel::BacklightPulses(level, 0) == 0 && Panel::BacklightPulses(level, level) == 0,
               "off and same level produce no pulses");
    }
}

void TestStandbyPolicy() noexcept
{
    PowerGovernor governor;
    PowerGovernorInputs in{};
    in.nowMs = 19999;
    Expect(governor.Evaluate(in).tier == PowerTier::ReadingIdle, "before dim");
    in.nowMs = 20000;
    Expect(governor.Evaluate(in).tier == PowerTier::Dimmed, "dim threshold");
    in.nowMs = 60000;
    const auto standby = governor.Evaluate(in);
    Expect(standby.tier == PowerTier::Standby && standby.displaySleep && !standby.enterLightSleep,
           "dark standby before sleep");
    in.nowMs = 63000;
    const auto sleep = governor.Evaluate(in);
    Expect(sleep.enterLightSleep && sleep.lightSleepSliceMs <= sleep.inputPollIntervalMs,
           "sleep bounded by keyboard latency");
    in.lastUserInputMs = in.nowMs;
    Expect(governor.Evaluate(in).tier == PowerTier::Active, "activity restores display");
    in.manualSleep = true;
    Expect(governor.Evaluate(in).enterLightSleep, "menu request bypasses idle delay");
    in.usbPresent = true;
    Expect(!governor.Evaluate(in).enterLightSleep, "USB active at full charge inhibits sleep");
    in = {};
    in.batteryPercent = 0U;
    in.batteryValid = false;
    in.criticalBatteryShutdown = true;
    const auto invalid = governor.Evaluate(in);
    Expect(!invalid.criticalShutdown && !invalid.estimatedRemainingMinutes &&
               invalid.targetBacklightPercent == 65U,
           "unknown battery cannot force shutdown or saver");
}

void TestLivePowerDisplay() noexcept
{
    using gbx::apps::desktop_shell::views::BatteryText;
    gbx::apps::desktop_shell::DesktopShellLiveContext live{};
    DesktopShell shell;
    shell.BindLiveContext(&live);
    std::array<char, 48> buf{};
    Expect(!shell.BatteryKnown() && BatteryText(shell, buf).empty(),
           "unknown until a valid reading");
    ShellPowerTelemetry telemetry{};
    telemetry.batteryMv = 3480;
    shell.SetPowerTelemetry(telemetry);
    shell.SetLocale(DesktopShell::Locale::English);
    shell.SetInputLayout(true);
    shell.SetBatteryState(17, false, true, true);
    Expect(shell.StatusBar().m_localeBadge.view() == "RU" && shell.StatusBar().m_lowWarning &&
               shell.StatusBar().m_batteryPercent == 17U,
           "input layout and hysteretic low warning survive a live status refresh");
    shell.SetInputLayout(false);
    Expect(shell.StatusBar().m_localeBadge.view() == "EN" && shell.StatusBar().m_lowWarning,
           "switching the IME preserves the pending battery warning");
    shell.SetBatteryState(5, false, true, true, true);
    Expect(shell.StatusBar().m_lowWarning &&
               BatteryText(shell, buf).find("Critical") != std::string_view::npos,
           "status and system row share the critical sample");
    shell.SetBatteryState(5, true);
    Expect(shell.StatusBar().m_charging && !shell.StatusBar().m_lowWarning &&
               BatteryText(shell, buf).find("Charging") != std::string_view::npos,
           "charging updates both views");
    shell.SetBatteryState(78, true, false);
    Expect(!shell.BatteryKnown() && !shell.IsCharging() && BatteryText(shell, buf).empty(),
           "ADC failure clears displayed values");
}
