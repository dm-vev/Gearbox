// Exercise the production display transitions, input pump and sleep supervisor together.
#pragma once

struct WakeInputFixture
{
    SoakEnv& env;
    sys::TDeckLiveServices& services;
    ui_apps::DesktopShell& shell;
    esp::DisplaySt7789 display{};
    esp::PeripheralPowerEsp32S3 periph{};
    esp::InputTDeck input{};
    esp::TouchGt911 touch{};
    sys::detail::TDeckKeyboardState keyboard{};
    pwr::PowerGovernor governor{};
    const pwr::PowerTargetState asleep = governor.Evaluate({65000, 0});
    const pwr::PowerTargetState awake = governor.Evaluate({65001, 65001});

    bool Apply(const pwr::PowerTargetState& target) noexcept
    {
        sys::detail::UpdateKeyboardLight(input, services, shell, target, 2000U);
        return sys::detail::ApplyDisplaySleepState(env.storageClock, target, display, periph, input,
                                                   touch, keyboard, services.Ime(), shell);
    }

    bool Sleep() noexcept
    {
        return sys::detail::SleepOrIdle(env.powerSup, env.kernel, input, keyboard, shell, asleep,
                                        env.kernel.NowMs(), true);
    }

    gbx::api::power::WakeSource Poll() noexcept
    {
        const auto source =
            sys::detail::PumpShellInputs(input, touch, keyboard, services, shell, 2000U,
                                         display.IsSleeping(), periph.IsTouchSleeping());
        env.powerSup.FinishWakePoll(source);
        return source;
    }
};

void CheckWakeGestures(WakeInputFixture& fixture) noexcept
{
    using gbx::api::power::WakeSource;
    using Key = bl::BootInputKey;
    auto& driver = esp::PowerControlEsp32S3::Instance();
    auto& input = fixture.input;
    auto& keyboard = fixture.keyboard;
    Check(fixture.Apply(fixture.asleep), "Display sleeps before wake gestures");
    driver.InjectHostWakePins(1ULL << esp::regs::kPinLoraDio1);
    Check(!fixture.Sleep() && !keyboard.wakeOnly && fixture.Poll() == WakeSource::Unknown &&
              fixture.env.powerSup.LastWakeReport().primary_source ==
                  WakeSource::LoraPacketReceived,
          "Radio wake leaves the display dark and the input pump idle");
    driver.InjectHostWakePins(1ULL << esp::regs::kPinTouchIrq);
    Check(fixture.Sleep() && keyboard.wakeOnly && fixture.Poll() == WakeSource::TouchPanel &&
              fixture.Apply(fixture.awake) && !keyboard.wakeOnly,
          "Touch wake survives the poll before the display is restored");
    const bl::u8 point[]{10U, 0U, 30U, 0U};
    esp::TouchRawSample sample{};
    Check(!fixture.touch.ConsumeFrame(0x81U, point, 2010U, sample) &&
              !fixture.touch.ConsumeFrame(0x80U, point, 2030U, sample) &&
              fixture.touch.ConsumeFrame(0x81U, point, 2050U, sample) && sample.began,
          "Wake contact is ignored through lift and the next contact starts normally");

    Check(fixture.Apply(fixture.asleep) && input.InjectTrackballEdge(Key::Click, true, 2100U) &&
              input.InjectTrackballEdge(Key::Click, false, 2130U) &&
              fixture.Poll() == WakeSource::Trackball && fixture.Apply(fixture.awake) &&
              fixture.shell.ViewMode() == ui_apps::ShellViewMode::HomeGrid && !keyboard.held &&
              !input.HasAnyTrackballActivity(),
          "A sleeping click wakes without confirming a selection");
    Check(input.InjectTrackballEdge(Key::Click, true, 2200U) &&
              fixture.Poll() == WakeSource::Trackball && keyboard.held &&
              input.InjectTrackballEdge(Key::Right, true, 2220U) &&
              input.InjectTrackballEdge(Key::Click, false, 2250U) &&
              fixture.Poll() == WakeSource::Trackball && !keyboard.held &&
              fixture.shell.ViewMode() == ui_apps::ShellViewMode::HomeGrid,
          "Awake trackball chords still consume the click release");
    const auto deep = fixture.governor.Evaluate({400000, 0, pwr::PowerProfileKind::Airplane});
    Check(fixture.Apply(deep) && fixture.periph.IsTouchSleeping() && !input.IsI2cSuspended() &&
              input.I2cPollIntervalMs() == 250U && fixture.Apply(fixture.awake) &&
              !fixture.periph.IsTouchSleeping(),
          "Deep standby parks only the touch panel and retains keyboard polling");
}

void TestWakeInput(SoakEnv& env, sys::TDeckLiveServices& services,
                   ui_apps::DesktopShell& shell) noexcept
{
    using gbx::api::power::WakeSource;
    using gbx::environment::input_method_service::BacklightPolicyMode;
    WakeInputFixture fixture{env, services, shell};
    auto& input = fixture.input;
    // The host clock is fixed. Initialize the first poll one sleep interval in the past.
    input.SetI2cPollIntervalMs(fixture.asleep.inputPollIntervalMs);
    input.Init();
    fixture.display.Init();
    auto& light = services.KeyboardBacklight();
    const auto policy = light.Policy();
    light.SetPolicy(BacklightPolicyMode::Manual, 2000U);
    light.OnKeyActivity(2000U);
    Check(fixture.Apply(fixture.awake) &&
              input.KeyboardBacklightLevel() == fixture.awake.targetKeyboardBacklight,
          "Keyboard light respects the governor ceiling");
    fixture.keyboard.held = true;
    Check(fixture.Apply(fixture.asleep) && fixture.display.IsSleeping() && !fixture.keyboard.held &&
              !fixture.periph.IsTouchSleeping() && input.KeyboardBacklightLevel() == 0U &&
              input.I2cPollIntervalMs() == 150U && !input.IsI2cSuspended(),
          "Sleep clears chords and lighting while preserving the GPIO46 polling fallback");
    input.InjectHostKeyboardByte('m');
    Check(!fixture.Sleep() && !input.IsI2cSuspended() &&
              env.powerSup.LastWakeReport().primary_source == WakeSource::ScheduledSyncTimer,
          "Timer resumes I2C without lighting the panel");
    Check(fixture.Poll() == WakeSource::PhysicalKeyboard &&
              env.powerSup.LastWakeReport().primary_source == WakeSource::PhysicalKeyboard &&
              shell.ViewMode() == ui_apps::ShellViewMode::MainMenu &&
              fixture.Apply(fixture.awake) && !fixture.display.IsSleeping() &&
              fixture.Poll() == WakeSource::Unknown,
          "One timed keyboard byte reaches the IME and replaces the timer attribution");
    shell.ReturnHome();
    CheckWakeGestures(fixture);
    light.SetPolicy(policy, 2300U);
}
