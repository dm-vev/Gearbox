// Layer: Verification — companion checks for TestWave3IntegrationSoak.cpp.
#pragma once
#include "TDeckWakeInputChecks.hpp"

void TestSleepDeadlines(SoakEnv& env) noexcept
{
    auto& driver = esp::PowerControlEsp32S3::Instance();
    auto& scheduler = env.kernel.Scheduler();
    const auto task = scheduler.CreateTask(8U, GBX_CORE_0_REALTIME);
    Check(task.has_value(), "create sleep deadline task");
    if (!task.has_value())
        return;
    const fnd::MonotonicTime now{env.kernel.NowMs() * 1000000ULL};
    const auto target = pwr::PowerGovernor{}.Evaluate({65000, 0});
    const auto attempts = env.powerSup.LightSleepAttempts();
    Check(scheduler.EnqueueTask(*task, now).is_ok() &&
              !env.powerSup.TryEnterLightSleep(target, &env.kernel) &&
              env.powerSup.LightSleepAttempts() == attempts && !env.kernel.IsCore1ParkedForSleep(),
          "runnable work prevents sleep before Core 1 parking");
    const auto deadline = fnd::Deadline::after(now, fnd::Duration::from_milliseconds(25));
    const auto before = driver.Stats().totalLightSleepMs;
    Check(scheduler.SleepUntil(*task, deadline, now).is_ok() &&
              env.powerSup.TryEnterLightSleep(target, &env.kernel) == esp::regs::kRtcWakeTimer &&
              driver.Stats().totalLightSleepMs - before == 25U &&
              !env.kernel.IsCore1ParkedForSleep(),
          "scheduler deadline precedes the keyboard poll");
    Check(scheduler.TerminateTask(*task, now).is_ok(), "remove sleep deadline task");
    const auto after = driver.Stats().totalLightSleepMs;
    Check(env.powerSup.TryEnterLightSleep(target, &env.kernel) == esp::regs::kRtcWakeTimer &&
              driver.Stats().totalLightSleepMs - after == 150U &&
              !env.kernel.IsCore1ParkedForSleep(),
          "idle scheduler respects the keyboard poll deadline");
}

void TestWakePolicy(SoakEnv& env) noexcept
{
    using gbx::api::power::WakeSource;
    using gbx::api::power::WakeSourceBit;
    auto& driver = esp::PowerControlEsp32S3::Instance();
    sys::TDeckPowerSupervisor supervisor(driver, esp::BatteryAdcEsp32S3::Instance(), env.bootStore,
                                         env.storageClock);
    pwr::PowerGovernor governor;
    auto target = governor.Evaluate({65000, 0});
    constexpr auto click = 1ULL << esp::regs::kPinTrackballClick;
    constexpr auto touch = 1ULL << esp::regs::kPinTouchIrq;
    constexpr auto radio = 1ULL << esp::regs::kPinLoraDio1;
    const auto both = supervisor.PlanWake(target, true);
    Check(both.lowPins == (click | touch) && both.highPins == radio &&
              both.sources.has(WakeSourceBit::PhysicalKeyboard) && both.timeoutMs == 150U,
          "keyboard is a bounded poll, independent of GPIO46");
    Check(supervisor.PlanWake(target, false).lowPins == click, "no touch wake without a panel");
    const auto bad = driver.BuildLightSleepWakeConfig(0U, click | (1ULL << 51U), click, false);
    Check(!bad.wakeupEnableMask, "invalid and conflicting pins cannot arm a wake");
    Check(!driver.EnterLightSleep(0U, click, 0U, true) && driver.Stats().sleepRejectCount,
          "no asserted source is not a GPIO wake");
    for (auto flag :
         {sys::WakeLockFlag::AudioStream, sys::WakeLockFlag::WifiBurst, sys::WakeLockFlag::UsbMsc,
          sys::WakeLockFlag::FlashOperation, sys::WakeLockFlag::OtaUpdate})
    {
        supervisor.SetWakeLock(flag, true);
        Check(!supervisor.TryEnterLightSleep(target), "wake lock inhibits entry");
        supervisor.SetWakeLock(flag, false);
    }
    const auto& report = supervisor.LastWakeReport();
    Check(report.cumulative_wake_count == 0 && !supervisor.LightSleepAttempts(),
          "inhibited entries do not fabricate wakes");
    Check(supervisor.TryEnterLightSleep(target) &&
              report.primary_source == WakeSource::ScheduledSyncTimer &&
              !report.should_illuminate_display(),
          "silent timer wake");
    supervisor.FinishWakePoll(WakeSource::PhysicalKeyboard);
    supervisor.FinishWakePoll(WakeSource::PhysicalKeyboard);
    Check(report.primary_source == WakeSource::PhysicalKeyboard &&
              report.wake_count_for(WakeSource::PhysicalKeyboard) == 1 &&
              !report.wake_count_for(WakeSource::ScheduledSyncTimer) &&
              !report.silent_background_wake_count,
          "timer detected a key, counted once");
    const auto checkPin = [&](std::uint64_t mask, WakeSource source, bool interactive) noexcept
    {
        driver.InjectHostWakePins(mask);
        Check(supervisor.TryEnterLightSleep(target, nullptr, true) == esp::regs::kRtcWakeGpio &&
                  report.primary_source == source &&
                  report.should_illuminate_display() == interactive,
              "armed polarity and human priority");
    };
    checkPin(radio, WakeSource::LoraPacketReceived, false);
    checkPin(touch, WakeSource::TouchPanel, true);
    checkPin(click | radio, WakeSource::Trackball, true);
    Check(report.cumulative_wake_count == 4 && report.silent_background_wake_count == 1,
          "wake report separates background and interactive");
    target = governor.Evaluate({400000, 0, pwr::PowerProfileKind::Airplane});
    const auto deep = supervisor.PlanWake(target, true);
    Check(deep.lowPins == click && !deep.highPins && deep.timeoutMs == 250 &&
              !deep.sources.has(WakeSourceBit::LoraPacketReceived),
          "no IRQ from a parked touch controller or sleeping radio");
}

void TestCriticalPersistence(SoakEnv& env) noexcept
{
    esp::BatteryAdcEsp32S3 adc;
    sys::TDeckPowerSupervisor supervisor(esp::PowerControlEsp32S3::Instance(), adc, env.bootStore,
                                         env.storageClock);
    struct Storage
    {
        unsigned attempts{};
        unsigned failures{1};
    } storage;
    supervisor.Initialize(
        [](void* ctx) noexcept
        {
            auto& state = *static_cast<Storage*>(ctx);
            return ++state.attempts > state.failures;
        },
        &storage);
    adc.InjectHostSampleMv(3450);
    for (int n = 0; n < 5; ++n)
        (void)supervisor.SampleBattery();
    Check(storage.attempts == 2 && supervisor.LastFlushSucceeded() &&
              supervisor.PreCutoffFlushCount() == 0,
          "one early checkpoint, one retry");
    storage.failures = 100;
    adc.InjectHostSampleMv(3290);
    for (int n = 0; n < 5; ++n)
        (void)supervisor.SampleBattery();
    Check(storage.attempts == 4 && !supervisor.LastFlushSucceeded() &&
              supervisor.PreCutoffFlushCount() == 1 && adc.LastReading().criticalShutdown,
          "final sync failure is observable and bounded, no shutdown loop");
    adc.InjectHostSampleMv(3850);
    for (int n = 0; n < 16; ++n)
        (void)supervisor.SampleBattery();
    storage.failures = 0;
    adc.InjectHostSampleMv(3290);
    for (int n = 0; n < 4; ++n)
        (void)supervisor.SampleBattery();
    Check(supervisor.PreCutoffFlushCount() == 2 && supervisor.LastFlushSucceeded() &&
              storage.attempts == 5,
          "recovered pack rearms cutoff and direct drop saves once");
}

void TestSoakLiveServices(SoakEnv& env) noexcept
{
    TestWakePolicy(env);
    TestCriticalPersistence(env);
    auto* ws = sys::detail::ResolveSystemPsramWorkspace();
    sys::TDeckLiveServices services(env.kernel, env.storageClock, *ws);
    const auto lRep = services.StartAll(5000ULL);
    Check(lRep.daemonsStarted == sys::TDeckLiveServices::kDaemonCount && lRep.xipMmuReady &&
              lRep.meshReady && lRep.audioReady && lRep.gnssReady && lRep.usbReady,
          "14 daemons + subsystems ready");
    auto& sets = env.storageClock.Settings();
    auto& clk = env.storageClock.Clock();
    Check(sets.SetTheme("daylight").is_ok() && sets.SetLanguage("ru").is_ok() &&
              sets.SaveFlashState(env.storageClock.Storage()).is_ok() &&
              clk.SetManualUtcSeconds(1767225600LL, &env.storageClock.RtcAdapter()).is_ok() &&
              clk.AddAlarm(7U, 30U, 0x7FU, "Wake").has_value() &&
              env.storageClock.NowLocal().year == 2026,
          "Saved settings + WallClock 2026");
    services.Ime().ToggleLayout();
    Check(services.Ime().ActiveLayout() == gbx::api::input::KeyboardLayoutId::RussianJcuken,
          "IME JCUKEN");
    std::array<std::uint8_t, 512U> dumpBuf{};
    gbx::kernel::core::FaultRecord fault{};
    fault.processId = 42U, fault.reason = GBX_FAULT_MEMORY_PROTECTION_VIOLATION,
    fault.instructionPointer = 0x42400100ULL;
    Check(env.kernel.HandleWorld1Fault(fault, "test_app", dumpBuf).has_value(), "World1 fault");
    env.powerSup.Initialize();
    std::uint64_t nowMs = 0U;
    for (int hour = 0; hour < 72; ++hour)
    {
        // Sample the services hourly but keep both CPUs running between samples.
        const auto endMs = nowMs + 3600000ULL;
        while (nowMs < endMs)
        {
            nowMs += 1000U;
            env.rtcPort.m_nowUs = nowMs * 1000ULL;
            env.kernel.RunCore1Step(nowMs);
            const auto fed = env.kernel.FeedCore0Watchdog(nowMs);
            if (!fed.is_ok() || env.kernel.Watchdog().LastHeartbeatMs(1U) != nowMs ||
                !env.kernel.CheckWatchdogs(nowMs).is_ok())
            {
                Check(false, "Soak WDT health");
                return;
            }
        }
        services.TickAll(nowMs);
        env.powerSup.SetWakeLock(sys::WakeLockFlag::WifiBurst, (hour % 6) == 0);
        pwr::PowerTargetState st =
            env.powerSup.Evaluate({nowMs, 10000ULL, pwr::PowerProfileKind::BatterySaver, false,
                                   false, false, false, 3900U, 72U, false});
        st.enterLightSleep = true;
        st.lightSleepSliceMs = 60000U;
        (void)env.powerSup.TryEnterLightSleep(st, &env.kernel);
        Check(!env.kernel.IsCore1ParkedForSleep(), "Core 1 released after sleep attempt");
    }
    Check(env.powerSup.LightSleepInhibitedCount() >= 12U &&
              env.powerSup.LightSleepAttempts() >= 50U &&
              env.kernel.QueryStatus().watchdogTrips == 0U && services.WifiOsi().LeakCount() == 0U,
          "72h soak: WakeLock, Light Sleep, 0 WDT, 0 leaks");
    TestSleepDeadlines(env);
    esp::BatteryAdcEsp32S3::Instance().Init();
    esp::BatteryAdcEsp32S3::Instance().InjectHostSampleMv(3200U);
    for (int i = 0; i < 8; ++i)
    {
        (void)esp::BatteryAdcEsp32S3::Instance().Sample();
    }
    Check(env.powerSup.PreCutoffFlushCount() >= 1U, "3.30 V cutoff flushed mounted FS");
}
void TestPowerCutSdRoundTrip() noexcept
{
    std::array<std::uint8_t, kTestFlashBytes> mem{};
    hr::MemoryNorFlashPort port{mem, 4096U, 0x520000U};
    port.ResetErased();
    esp::FlashStorage rawFlash{false};
    sys::TDeckStorageClock sc{rawFlash};
    tw::MockSdDevice sdDev{true};
    Check(vfs::Fat32FileSystem::FormatVolume(sdDev, "GBXSD", 1U).is_ok(), "Formatted FAT32 SD");
    const auto rep = sc.MountAll({&port, nullptr, &sdDev, {}, nullptr, true});
    auto asBytes = [](std::string_view s) noexcept
    {
        return std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(s.data()),
                                             s.size()};
    };
    Check(rep.flashMounted && rep.sdMounted &&
              sc.Storage().WriteFlashAtomic("cfg.txt", asBytes("version=1;theme=obsidian")).is_ok(),
          "Mounted /flash+/sd and wrote cfg.txt");
    port.ArmPowerCutAfterOps(1U);
    Check(!sc.Storage().WriteFlashAtomic("cfg.txt", asBytes("version=2;partial")).is_ok() &&
              port.WasPowerCutTriggered(),
          "Power cut triggered mid-write");
    port.ClearPowerCut();
    const std::string_view note = "Hello Gearbox6 Wave3 SD";
    std::array<std::uint8_t, 64U> rb{};
    const bool noteOk = sc.Settings().SaveNote(sc.Storage(), "note.txt", note).is_ok();
    const auto rd = sc.Settings().LoadNote(sc.Storage(), "note.txt", rb);
    std::array<std::uint8_t, 128U> appBin{};
    appBin.fill(0x5AU);
    Check(noteOk && rd.has_value() && *rd == note.size() &&
              std::memcmp(rb.data(), note.data(), note.size()) == 0 &&
              sc.Storage().EnsureFlashDirectory("apps").is_ok() &&
              sc.Storage().WriteFlashAtomic("apps/demo.gbx", appBin).is_ok(),
          "SD note + /flash/apps/demo.gbx");
    auto* ws = sys::detail::ResolveSystemPsramWorkspace();
    std::array<std::uint8_t, 8U * 65536U> poolMem{};
    sys::TDeckKernelRuntime kRuntime{};
    const auto boot = kRuntime.Boot({poolMem.data(), poolMem.size(), ws, 5000U, 0ULL, false, {}});
    Check(boot.is_ok(), "Booted local kernel");
    if (!boot.is_ok())
        return;
    sys::TDeckLiveServices svc(kRuntime, sc, *ws);
    Check(svc.StartAll(0ULL).packagesRegistered >= 1U && svc.EnableUsbMassStorageSd().is_ok(),
          "ScanPackages + USB-MSC LUN bound");
    Check(!sc.IsSdMounted() && !sc.SdFs().IsMounted() && !sc.Storage().ReadSd("notes/note.txt", rb),
          "Local SD access fenced during USB export");
    Check(svc.SetUsbMode(gbx::hardware::abstract::UsbDeviceMode::ChargingOnly).is_ok() &&
              sc.IsSdMounted() && sc.Settings().LoadNote(sc.Storage(), "note.txt", rb).has_value(),
          "USB release remounts local FAT");
    auto& bus = sc.Arbiter();
    const auto held = bus.AcquireBus(sc.Spi2Slots().radioSlot);
    Check(held.has_value() &&
              bus.AcquireBus(sc.Spi2Slots().displaySlot, 1U).error() ==
                  gbx::foundation::StatusCode::TimedOut &&
              bus.ReleaseBus(held->ticketId).is_ok(),
          "Frozen clock cannot strand competing display lease");
}
void TestHardwareTyping(sys::TDeckLiveServices& svc, ui_apps::DesktopShell& sh) noexcept
{
    using Key = bl::BootInputKey;
    sys::detail::TDeckKeyboardState state{};
    std::uint64_t ms = 205;
    auto byte = [&](bl::u8 raw, bool chord = false)
    { sys::detail::RouteKeyboardByteThroughIme(raw, svc, sh, ++ms, chord); };
    auto roll = [&](Key key, bool pressed = true)
    { sys::detail::RouteTrackball({key, pressed, false, 0}, state, svc, sh, ++ms); };
    sh.ReturnHome();
    svc.Ime().Reset();
    svc.Ime().SetLayout(gbx::api::input::KeyboardLayoutId::EnglishQwerty);
    roll(Key::Click);
    byte(' ', state.held);
    state.used = true;
    roll(Key::Click, false);
    Check(sh.ViewMode() == ui_apps::ShellViewMode::HomeGrid && svc.Ime().LocaleBadge() == "RU",
          "Click chord switches layout without confirming");
    byte('q');
    byte('Q', true);
    byte(0x03);
    Check(svc.Clipboard().Paste(ms) == "йЁ", "Physical JCUKEN and overflow reach search");
    roll(Key::Left);
    byte('s', true);
    roll(Key::Left);
    byte(0x18);
    Check(svc.Clipboard().Paste(ms) == "й", "Selection and Cut use codepoint offsets");
    byte(0x16);
    byte(0x01);
    byte(0x03);
    Check(svc.Clipboard().Paste(ms) == "йЁ", "Paste then Select All and Copy");
    byte('d');
    byte(0x08, true);
    byte('\t', true);
    byte('Q');
    byte(0x03);
    Check(svc.Clipboard().Paste(ms) == "вЯ", "Phonetic and forward delete at end");
    sh.ReturnHome();
    byte(0x16);
    Check(sh.ViewMode() == ui_apps::ShellViewMode::HomeGrid, "Paste cannot trigger shortcuts");
    byte('m');
    Check(sh.ViewMode() == ui_apps::ShellViewMode::MainMenu, "Physical shortcut survives RU");
    sh.ReturnHome();
    svc.Clipboard().ClearAll();
    sys::detail::RouteTouchSample({true, 30, 50, 400, true, false}, sh, 400);
    sh.Tick(900);
    sys::detail::RouteTouchSample({false, 30, 50, 1200, false, true}, sh, 1200);
    Check(sh.ViewMode() == ui_apps::ShellViewMode::HomeGrid &&
              sh.ActiveModal() == ui_apps::MenuModalKind::None,
          "Sensor silence and cancellation produce no long press or tap");
    sys::detail::RouteTouchSample({true, 30, 50, 1300, true, false}, sh, 1300);
    sys::detail::RouteTouchSample({false, 30, 50, 1350}, sh, 1366);
    Check(sh.CurrentApp() == ui_apps::ActiveAppId::Clock, "Debounced physical tap opens Clock");
    sh.ReturnHome();
}

void TestWave5UsbPowerImePersistence(SoakEnv& env) noexcept
{
    auto* ws = sys::detail::ResolveSystemPsramWorkspace();
    tw::MockSdDevice sdDev{true};
    Check(vfs::Fat32FileSystem::FormatVolume(sdDev, "GBXSD", 1U).is_ok(), "Formatted Wave5 SD");
    sys::TDeckLiveServices svc(env.kernel, env.storageClock, *ws);
    auto& usb = svc.Usb();
    ha::UsbMassStorageLunBinding lun{&sdDev, false, 1U};
    Check(svc.StartAll(0ULL).usbReady &&
              usb.configure_mode(ha::UsbDeviceMode::MassStorageBlockBridge, &lun).is_ok(),
          "Wave 5 MSC LUN attached");
    std::array<std::uint8_t, 128U> resp{};
    std::size_t rLen = 0U;
    bool stall = false;
    using S8 = std::array<std::uint8_t, 8U>;
    const S8 getCfg{0x80U, 6U, 0U, 2U, 0U, 0U, 0xFFU, 0U}, setAddr{0U, 5U, 7U, 0U, 0U, 0U, 0U, 0U};
    const S8 setCfg{0U, 9U, 1U, 0U, 0U, 0U, 0U, 0U}, maxLun{0xA1U, 0xFEU, 0U, 0U, 0U, 0U, 1U, 0U};
    std::array<std::uint8_t, 31U> cbw{0x55U, 0x53U, 0x42U, 0x43U, 0x34U, 0x12U, 0U, 0U, 36U, 0U,
                                      0U,    0U,    0x80U, 0U,    6U,    0x12U, 0U, 0U, 0U,  36U};
    std::array<std::uint8_t, 64U> bi{};
    Check(usb.ProcessEp0Setup(getCfg, resp, rLen, stall) && !stall && rLen == 32U &&
              usb.ProcessEp0Setup(setAddr, resp, rLen, stall) && usb.DeviceAddress() == 7U &&
              usb.ProcessEp0Setup(setCfg, resp, rLen, stall) && usb.IsConfigured() &&
              usb.ProcessEp0Setup(maxLun, resp, rLen, stall) && rLen == 1U && resp[0] == 0U &&
              usb.FeedMscBulkOut(cbw).is_ok() && usb.DrainMscBulkIn(bi) == 36U &&
              std::memcmp(bi.data() + 8U, "GBXOS", 5U) == 0 && usb.DrainMscBulkIn(bi) == 13U &&
              bi[12] == 0U,
          "DWC2 EP0 MSC + BOT INQUIRY/CSW");
    Check(usb.configure_mode(ha::UsbDeviceMode::CdcAcmSerial).is_ok() &&
              usb.ProcessEp0Setup(getCfg, resp, rLen, stall) && rLen == 67U &&
              usb.configure_mode(ha::UsbDeviceMode::CompositeConsoleMassStorage, &lun).is_ok() &&
              usb.BuildConfigurationDescriptor(resp) == 98U && resp[66] == 1U && resp[67] == 2U,
          "CDC-ACM (67 B) and Composite (98 B)");
    std::uint32_t hits = 0U;
    auto cb = [](std::uint64_t, void* c) noexcept { ++(*static_cast<std::uint32_t*>(c)); };
    env.kernel.SetCore1WorkCallback(cb, &hits);
    const auto nowMs = env.kernel.Watchdog().LastHeartbeatMs(1U) + 100U;
    env.kernel.RunCore1Step(nowMs);
    const bool parked =
        env.kernel.ParkCore1ForSleep().is_ok() && env.kernel.IsCore1ParkedForSleep();
    env.kernel.RunCore1Step(nowMs + 1U);
    env.kernel.ResumeCore1AfterSleep();
    env.kernel.SetCore1WorkCallback(nullptr, nullptr);
    Check(hits == 1U && parked && !env.kernel.IsCore1ParkedForSleep(), "Core 1 cb + sleep park");
    auto* ui = new (ws->shellStorage.data()) sys::ShellWorkspace();
    auto* shell = &ui->shell;
    auto& liveCtx = ui->live;
    Check(sys::IsAddressInSystemPsram(shell) && sys::IsAddressInSystemPsram(&liveCtx),
          "Shell and live context share the reserved PSRAM slot");
    ui_apps::LiveSettingsSnapshot snap{};
    // Save/restore theme, locale, PIN, OOBE, bridge host, IME backlight, and panic wipe.
    (void)snap.theme.assign("daylight");
    (void)snap.language.assign("ru");
    Check(snap.pins.Enroll("4242", "8675309"), "Enroll PIN");
    (void)snap.bridgeHost.assign("198.244.165.114:8443");
    snap.oobeCompleted = true;
    sys::detail::SavePersistedSettingsSnapshot(env.storageClock, liveCtx, snap);
    sys::detail::LoadPersistedSettingsIntoShell(env.storageClock, *shell, liveCtx, 100ULL);
    sys::detail::PushLiveClockGnss(100ULL, env.storageClock, svc, *shell);
    sys::detail::RouteKeyboardByteThroughIme('q', svc, *shell, 200ULL);
    Check(shell->CurrentLocale() == ui_apps::DesktopShell::Locale::Russian &&
              !shell->IsOobeActive() &&
              liveCtx.bridgeStatus.endpoint.view() == "198.244.165.114:8443" &&
              svc.KeyboardBacklight().IsLit(),
          "Settings, OOBE, bridge, IME backlight");
    TestHardwareTyping(svc, *shell);
    TestWakeInput(env, svc, *shell);
    sys::detail::WipeFlashSecrets(env.storageClock, liveCtx);
    Check(env.storageClock.Settings().Store().Count() == 0U &&
              liveCtx.bridgeStatus.endpoint.view().empty(),
          "PanicWipe cleared");
    ui->~ShellWorkspace();
}
