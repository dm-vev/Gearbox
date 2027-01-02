// Layer: Verification — exercisers for the real system image adapters.
#pragma once
#include "TDeckSerialChecks.hpp"

void VerifySerial(ui_apps::DesktopShell& shell, sys::TDeckLiveServices& svc,
                  tw::MockSdDevice& sd) noexcept
{
    using Mode = ha::UsbDeviceMode;
    auto& usb = svc.Usb();
    Check(usb.configure_mode(Mode::ChargingOnly).is_ok(), "USB baseline");
    shell.OpenCatalogApp("gbx.terminal", 1000U);
    auto* term = &shell.LiveContext()->terminal->Screen();
    Check(usb.active_mode() == Mode::CdcAcmSerial && term &&
              term->GetActiveTab() == gbx::apps::terminal::TerminalTab::UartMonitor,
          "Catalog opens CDC");
    Check(shell.NeedsContinuousTick(), "Terminal requires continuous polling");
    CheckCdcTraffic(shell, usb);
    CheckTerminalView(shell);
    CheckUart(shell);
    shell.ReturnHome();
    Check(!shell.NeedsContinuousTick(), "No terminal polling on home");
    Check(usb.active_mode() == Mode::ChargingOnly, "Restore mode on exit");
    ha::UsbMassStorageLunBinding lun{&sd, false, 1U};
    Check(usb.configure_mode(Mode::MassStorageBlockBridge, &lun).is_ok(), "Mount test USB");
    shell.OpenApp(ui_apps::ActiveAppId::Terminal, 1100U);
    shell.ReturnHome();
    Check(usb.active_mode() == Mode::MassStorageBlockBridge, "Preserve mass storage");
    Check(usb.configure_mode(Mode::ChargingOnly).is_ok(), "Unmount test USB");
    shell.OpenApp(ui_apps::ActiveAppId::Terminal, 1200U);
    Check(usb.active_mode() == Mode::CdcAcmSerial, "Direct activation opens CDC");
    shell.ReturnHome();
}

#include "World1DispatchChecks.hpp"
const GbxSystemCallTableV1* g_table = nullptr;
GbxProcessId g_appPid{};
void SetNotesScope(std::span<std::uint8_t> data) noexcept
{
    GbxPackageHeader pkg{};
    std::memcpy(&pkg, data.data(), sizeof(pkg));
    auto& caps = pkg.manifest.capabilities;
    caps.rule_count = 1;
    caps.rules[0] = {GBX_SCOPE_VFS_PATH_PREFIX, GBX_CAP_SCOPE_ACCESS_READ, 14, "/sd/apps/notes"};
    pkg.header_crc32 = gbx::kernel::loader::PackageVerifier::ComputeHeaderCrc32(pkg);
    std::memcpy(data.data(), &pkg, sizeof(pkg));
}

void CheckRunningSlot(sys::TDeckDaemonExecutor* executor, sys::TDeckStorageClock& clock,
                      gbx::kernel::loader::GbxImageLoader& loader) noexcept
{
    if (g_table)
    {
        auto& io =
            *new (reinterpret_cast<void*>(loader.FindLoaded(g_appPid)->stackBase)) DispatchIo{};
        CheckWorld1(*g_table, clock, io);
        const auto slot = executor->QueryApplication(g_appPid);
        Check(slot.has_value() && slot->effectiveCapabilities == GBX_CAP_VFS_READ, "Read ceiling");
        auto& frame = io.frame;
        frame = {};
        frame.syscall_number = GBX_SYSCALL_CLOCK_READ;
        auto& value = io.lo;
        Check(g_table->invoke(g_table->gate_context, &frame, &value, nullptr) == 0,
              "Persistent clock dispatch");
        frame.syscall_number = GBX_SYSCALL_SYSTEM_REBOOT;
        Check(g_table->invoke(g_table->gate_context, &frame, &value, nullptr) != 0,
              "Deny privileged call");
        Check(executor->KillApplication(g_appPid).is_ok(), "Slot teardown");
    }
}
void VerifyLaunch(sys::TDeckRuntimeAssembly& a, ui_apps::DesktopShellLiveContext& live,
                  sys::TDeckStorageClock& clock,
                  gbx::kernel::loader::GbxImageLoader& loader) noexcept
{
    auto* executor = a.DaemonExecutor();
    Check(executor->HasSyscallBackend(), "Live syscall backend registered");
    executor->SetAppLaunchTrampoline(
        [](std::uintptr_t, const GbxSystemCallTableV1* table, GbxProcessId pid,
           GbxHandle) noexcept -> std::int32_t
        {
            g_table = table;
            g_appPid = pid;
            return 0;
        });
    std::array<std::uint8_t, 12288U> data{};
    const auto len = tw::BuildValidGbxPackage(
        data, GBX_CAP_VFS_READ,
        gbx::kernel::architecture::isa::host::HostRelocator::DefaultHostMachine());
    SetNotesScope(data);
    constexpr std::string_view manifest =
        R"({"id":"notes","psram_quota_bytes":131072,"stack_bytes":8192,"capabilities":0xffffffff})";
    const auto caller = sys::VfsStorageFileAdapter::SystemCaller();
    (void)clock.Vfs().Mkdir("/sd/apps", caller);
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/apps/notes/app.gbx", {data.data(), len})
                  .is_ok() &&
              sys::detail::WriteVfsFileHelper(
                  clock, "/sd/apps/notes/manifest.json",
                  {reinterpret_cast<const std::uint8_t*>(manifest.data()), manifest.size()})
                  .is_ok(),
          "Write synthetic package");
    Check(!live.launchGbxPackage(live.hostCtx, "../invalid") &&
              live.launchGbxPackage(live.hostCtx, "notes") && g_table &&
              g_table->struct_size == sizeof(*g_table) &&
              g_table->abi_version.major == GBX_ABI_VERSION_MAJOR && g_table->invoke &&
              g_table->gate_context,
          "Shell launched verified slot with ABI table");
    CheckRunningSlot(executor, clock, loader);
    g_table = nullptr;
    Check(live.launchGbxPackage(live.hostCtx, "notes") && g_table, "Relaunch after kill");
    if (g_table)
    {
        auto& exitFrame = *new (reinterpret_cast<void*>(loader.FindLoaded(g_appPid)->stackBase))
                              GbxSystemCallFrame{};
        exitFrame.syscall_number = GBX_SYSCALL_PROCESS_EXIT;
        Check(g_table->invoke(g_table->gate_context, &exitFrame, nullptr, nullptr) == 0 &&
                  !executor->QueryApplication(g_appPid),
              "Process exit reaps slot");
    }
    g_table = nullptr;
    executor->SetAppLaunchTrampoline(nullptr);
    Check(executor->LaunchGbxApplication("notes", 1U).error().code() ==
              fnd::StatusCode::NotSupported,
          "No phantom launch");
    executor->SetAppLaunchTrampoline(
        [](std::uintptr_t, const GbxSystemCallTableV1* table, GbxProcessId,
           GbxHandle) noexcept -> std::int32_t
        {
            g_table = table;
            return 0;
        });
    const auto denied = tw::BuildValidGbxPackage(
        data, GBX_CAP_VFS_WRITE,
        gbx::kernel::architecture::isa::host::HostRelocator::DefaultHostMachine());
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/apps/notes/app.gbx", {data.data(), denied})
                  .is_ok() &&
              !live.launchGbxPackage(live.hostCtx, "notes") && !g_table,
          "Deny launch above read ceiling before trampoline");
    executor->SetAppLaunchTrampoline(nullptr);
}

namespace audio = gbx::environment::audio_mixer_service;
void VerifyEq() noexcept
{
    sys::detail::AudioEqualizer eq{};
    std::array<std::int16_t, 400U> signal{};
    signal[0] = 30000;
    const auto original = signal;
    eq.Reset(384000U, {12, 12, 12, 12, 12});
    eq.Reset(48000U, {});
    eq.Apply(signal, 2U);
    Check(signal == original, "Neutral EQ bit-exact");
    eq.Reset(16000U, {0, 0, 0, 0, 12});
    eq.Apply(signal, 2U);
    Check(signal == original, "EQ bypass above Nyquist");
    eq.Reset(16000U, {0, 0, 0, 12, 0});
    eq.Apply(signal, 2U);
    Check(signal[0] == 32767 && signal[2] != 0, "EQ boost and saturation");
    for (std::size_t i = 1; i < signal.size(); i += 2U)
    {
        Check(!signal[i], "EQ channel isolation");
    }
    signal = original;
    eq.Reset(16000U, {0, 0, 0, -12, 0});
    eq.Apply(signal, 2U);
    Check(signal[0] < 30000, "EQ cut");
    eq.Reset(16000U, {0, 0, 0, -12, 0});
    signal.fill(0);
    eq.Apply(signal, 2U);
    Check(signal[0] == 0, "EQ history reset");
}

void VerifyFlac(sys::TDeckStorageClock& clock, sys::TDeckRadioAudioPump& pump) noexcept
{
    std::array<std::uint8_t, 54U> flac{'f', 'L', 'a', 'C', 128U, 0U, 0U, 34U, 0U, 16U, 0U, 16U};
    fnd::write_big_endian_u64(flac.data() + 18U, (8000ULL << 44U) | (15ULL << 36U) | 16U);
    auto* frame = flac.data() + 42U;
    frame[0] = 255U;
    frame[1] = 248U;
    frame[2] = 0x64U;
    frame[3] = 8U;
    frame[5] = 15U;
    frame[6] = audio::FlacDecoder::ComputeCrc8({frame, 6U});
    frame[8] = 0x12U;
    frame[9] = 0x34U;
    fnd::write_big_endian_u16(frame + 10U, audio::FlacDecoder::ComputeCrc16({frame, 10U}));
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/music/a.flac", flac).is_ok() &&
              pump.StartPlayback("/sd/music/a.flac", 1U).is_ok(),
          "FLAC seek");
    const auto before = pump.Stats().audioTxSamples;
    pump.PumpAudio(1210U);
    Check(pump.Stats().audioTxSamples - before == 8U && pump.LastRmsLevel() == 0x1234,
          "FLAC partial frame discard");
    std::array<std::uint8_t, 88U> indexed{};
    std::copy_n(flac.data(), 42U, indexed.data());
    indexed[4U] = 0;
    indexed[25U] = 32U;
    indexed[42U] = 0x83U;
    indexed[45U] = 18U;
    indexed[53U] = 16U;
    indexed[61U] = 12U;
    indexed[63U] = 16U;
    std::copy_n(frame, 12U, indexed.data() + 64U);
    frame[4] = 1U;
    frame[6] = audio::FlacDecoder::ComputeCrc8({frame, 6U});
    frame[8] = 0x22U;
    fnd::write_big_endian_u16(frame + 10U, audio::FlacDecoder::ComputeCrc16({frame, 10U}));
    std::copy_n(frame, 12U, indexed.data() + 76U);
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/indexed.flac", indexed).is_ok() &&
              pump.StartPlayback("/sd/indexed.flac", 2U).is_ok(),
          "FLAC seek table");
    pump.PumpAudio(1212U);
    Check(pump.LastRmsLevel() == 0x2234, "Seek point starts on marked frame");
}

void VerifyMp3(sys::TDeckStorageClock& clock, sys::TDeckRadioAudioPump& pump) noexcept
{
    std::array<std::uint8_t, 394U> mp3{'I', 'D', '3', 3U};
    for (const auto start : {10U, 202U})
    {
        mp3[start] = 255U;
        mp3[start + 1U] = 251U;
        mp3[start + 2U] = 84U;
        mp3[start + 3U] = 196U;
    }
    constexpr auto mp = "/sd/music/b.mp3";
    Check(sys::detail::WriteVfsFileHelper(clock, mp, mp3).is_ok() &&
              pump.AudioDurationMs(mp) == 48U && pump.StartPlayback(mp, 30U).is_ok(),
          "ID3 and MPEG frame scan");
    const auto prev = pump.Stats().audioTxSamples;
    pump.PumpAudio(1220U);
    Check(pump.Stats().audioTxSamples == prev, "No MP3 preroll output");
    pump.PumpAudio(1230U);
    Check(pump.Stats().audioTxSamples - prev == 864U, "MP3 exact intra-frame seek");
    std::memcpy(mp3.data() + 31U, "Xing", 4U);
    mp3[38U] = 1U;
    mp3[42U] = 100U;
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/music/c.mp3", mp3).is_ok() &&
              sys::detail::WriteVfsFileHelper(clock, "/sd/music/invalid.wav", mp3).is_ok(),
          "Xing and invalid fixtures");
}

void VerifyAudio(sys::TDeckRuntimeAssembly& a, ui_apps::DesktopShellLiveContext& live,
                 sys::TDeckStorageClock& clock) noexcept
{
    VerifyEq();
    auto& pump = *a.RadioAudio();
    std::array<std::uint8_t, 44U + 640U + 10U> wav{};
    audio::WavReader::EncodePcm16Header(8000U, 2U, 640U, std::span{wav}.first<44U>());
    for (unsigned i = 44U + 320U; i < 44U + 640U; i += 2U)
    {
        fnd::write_little_endian_u16(wav.data() + i, 1000U);
    }
    constexpr auto path = "/sd/music/mark.wav";
    Check(sys::detail::WriteVfsFileHelper(clock, path, wav).is_ok(), "WAV fixture");
    Check(pump.StartPlayback(path, 10U).is_ok(), "WAV seek");
    pump.PumpAudio(1200U);
    Check(pump.LastRmsLevel() == 1000U, "WAV complete frames and data boundary");
    Check(pump.SetEqBandGainDb(2U, 20).is_ok() && pump.EqBandDb(2U) == 12 &&
              pump.StartPlayback(path, 10U).is_ok(),
          "Set pump EQ and seek");
    pump.PumpAudio(1201U);
    Check(pump.LastRmsLevel() != 1000U && pump.SetEqBandGainDb(2U, 0).is_ok(),
          "Playback EQ before mixer");
    Check(pump.StartPlayback(path, 5000U).is_ok() && !pump.IsPlaying(), "EOF clamp");

    VerifyFlac(clock, pump);
    VerifyMp3(clock, pump);
    Check(live.media->ScanMusicLibrary().is_ok(), "Scan music");
    auto& deck = live.media->Deck();
    Check(deck.TrackCount() == 4U, "Skip malformed audio");
    for (std::size_t i = 0U; i < deck.TrackCount(); ++i)
    {
        const auto track = deck.TrackAt(i);
        const auto name = track->path.view();
        Check(track->durationMs == (name == path              ? 20U
                                    : name.ends_with("b.mp3") ? 48U
                                    : name.ends_with(".flac") ? 2U
                                                              : 2400U),
              "Accurate listed duration");
    }
    (void)pump.StopPlayback();
}
