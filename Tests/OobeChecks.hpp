// Synthetic wizard flow including rejection, retry and explicit offline setup.
#pragma once
bool TestSetupFields() noexcept
{
    using K = ShellKey;
    DesktopShellLiveContext live{};
    live.hostCtx = &live;
    live.configureRadio = [](void*, LiveRadioSettings) noexcept { return true; };
    live.applyTimeZone = [](void*, std::int16_t minutes) noexcept { return minutes == 0; };
    live.configureBridge = [](void*, std::string_view host, std::string_view token) noexcept
    { return host == "192.0.2.9:443" && token.size() == 4U; };
    live.persistSettings = [](void*, const LiveSettingsSnapshot&) noexcept {};
    g_shell.BindLiveContext(&live);
    g_shell.StartOobe(40000U);
    const auto key = [](K value, char c = 0) noexcept
    { g_shell.HandleInput({value, c, true}, 40100U); };
    const auto type = [&](std::string_view input) noexcept
    {
        for (char c : input)
        {
            key(K::Char, c);
        }
    };
    const auto step = []() noexcept
    { return static_cast<OobeStep>(g_shell.Security().m_oobe.m_step); };
    key(K::Enter);
    bool ok = Expect(step() == OobeStep::Wifi && live.wifiScanRequested, "Wizard requests scan");
    (void)RenderCrc();
    key(K::Enter);
    ok &= Expect(step() == OobeStep::LoraRegion && live.wifiScanCancel, "Offline next is radio");
    key(K::Enter);
    key(K::Enter);
    ok &= Expect(step() == OobeStep::Timezone, "Clock failure must block setup");
    key(K::Down);
    key(K::Enter);
    key(K::Enter);
    key(K::Enter);
    ok &= Expect(step() == OobeStep::Pin && g_shell.LiveClock().tzOffsetMinutes == 0,
                 "Reject empty pair");
    key(K::Up);
    type("1357");
    key(K::Enter);
    type("1357");
    key(K::Enter);
    ok &=
        Expect(step() == OobeStep::Pin && g_shell.Security().m_oobe.m_invalid, "Reject equal PINs");
    key(K::Backspace);
    key(K::Enter);
    ok &= Expect(step() == OobeStep::Pin, "Reject short panic PIN");
    key(K::Char, '9');
    key(K::Enter);
    key(K::Enter);
    key(K::Enter);
    ok &= Expect(step() == OobeStep::Bridge, "Missing token blocked");
    type("test");
    key(K::Enter);
    ok &= Expect(g_shell.Security().m_oobe.m_invalid, "Failed endpoint rejected");
    key(K::Up);
    type("192.0.2.9:443");
    key(K::Enter);
    gbx::tests::SetupEntropy entropy;
    key(K::Enter);
    ok &= Expect(!g_shell.Security().pins.configured && g_shell.IsOobeActive() &&
                     !g_shell.BuildSettingsSnapshot().oobeCompleted && !live.settingsSaved,
                 "Failed write is retryable");
    live.persistSettings = [](void* ptr, const LiveSettingsSnapshot& s) noexcept
    {
        static_cast<DesktopShellLiveContext*>(ptr)->settingsSaved =
            s.oobeCompleted && s.finishingSetup && s.pins.configured && s.pins.panicEnabled &&
            s.unlockPin.empty() && s.panicPin.empty();
    };
    key(K::Enter);
    const auto& state = g_shell.Security();
    ok &= Expect(!g_shell.IsOobeActive() && g_shell.BuildSettingsSnapshot().oobeCompleted &&
                     g_shell.ViewMode() == ShellViewMode::HomeGrid && state.pins.configured &&
                     state.m_oobe.m_pin.empty() && state.m_oobe.m_panicDraft.empty(),
                 "Completion after successful retry scrubs drafts");
    g_shell.BindLiveContext(nullptr);
    return ok;
}
