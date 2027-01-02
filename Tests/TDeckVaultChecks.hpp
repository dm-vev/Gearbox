// Layer: Tests | Security settings checkpoint and T-Deck IME clipboard integration
#pragma once

void VerifyVaultBridge(ui_apps::DesktopShell& shell, ui_apps::DesktopShellLiveContext& live,
                       sys::TDeckLiveServices& services, sys::TDeckStorageClock& clock)
{
    using K = ui_apps::ShellKey;
    using Store = gbx::apps::security_vault::VaultStore;
    const auto key = [&](K k, char c = 0) { shell.HandleInput({k, c, true}, 1000); };
    const auto submit = [&](std::string_view value)
    {
        for (char c : value)
            key(K::Char, c);
        key(K::Enter);
    };
    shell.OpenApp(ui_apps::ActiveAppId::SecurityVault, 1000);
    submit("7384");
    submit("7384");
    key(K::Char, 'a');
    submit("Example");
    submit("owner");
    submit("temporary");
    key(K::Enter);
    key(K::Enter);
    key(K::Enter);
    key(K::Tab);
    key(K::Char, 'c');
    Check(services.Clipboard().Paste(1000) == "temporary" &&
              services.Clipboard().IsLatestSensitive(1000),
          "Vault copy reaches IME as a sensitive item");
    key(K::Tab);
    key(K::Enter);
    key(K::Down);
    key(K::Enter);
    key(K::Down);
    key(K::Enter);
    key(K::Enter);
    shell.ReturnHome();
    Check(clock.Settings().LoadFlashState(clock.Storage()).is_ok(), "Reload security checkpoint");
    sys::detail::LoadPersistedSettingsIntoShell(clock, shell, live, 1010);
    const auto saved = shell.BuildSettingsSnapshot();
    Check(saved.policy.lockMinutes == 2 && saved.policy.clipboardSeconds == 60 &&
              saved.policy.wipeFailures == 5,
          "Flash round trip of all three policy rows");
    Check(services.Clipboard().Paste(30999) == "temporary", "Original deadline preserved");
    const auto rev = services.Clipboard().Revision();
    shell.Tick(31000);
    Check(services.Clipboard().Revision() != rev && !services.Clipboard().HasContent(31000),
          "Shell tick expired IME entry after leaving vault");
    Check(shell.CopySensitive("sensitive", 31001), "Copy again");
    shell.LockScreen(31002);
    Check(!services.Clipboard().HasContent(31003) &&
              shell.SubmitLockPin("2468", 31004) == ui_apps::PinAttemptOutcome::Unlocked,
          "Lock scrubs system clipboard, verifier survives reload");
    bool panic = false;
    Check(!saved.pins.Verify("98765", panic) && panic, "Setup panic verifier survives reload");
    const auto& hooks = *live.vaultHooks;
    std::array<std::uint8_t, 2048> bytes{};
    const auto n = hooks.readFile(hooks.userContext, Store::kPath, bytes);
    Check(n && *n && hooks.scrubFile(hooks.userContext, Store::kPath).is_ok() &&
              !hooks.readFile(hooks.userContext, Store::kPath, bytes),
          "FAT32 guarded vault write and scrub");
}

void CheckVerifier(sys::TDeckStorageClock& clock, std::string_view expected)
{
    auto& store = clock.Settings().Store();
    const auto scope = gbx::environment::settings_broker_service::SettingsScope::System;
    ui_apps::DevicePins pins{};
    bool panic = false;
    const auto verifier = store.Get(scope, "auth.verifier");
    Check(store.Get(scope, "sys.oobe_done").value_or("") == "1" && verifier &&
              sys::detail::security_settings::Decode(*verifier, pins) &&
              pins.Verify(expected, panic) && !panic && !store.Get(scope, "auth.unlock_pin") &&
              !store.Get(scope, "auth.panic_pin"),
          "OOBE persisted only a verifier");
}
