/* Gearbox6 OS — TDeckMediaChecks.hpp */
#pragma once

#include "TDeckPeripheralChecks.hpp"

using LiveAudio = gbx::apps::media_player::MediaLiveAudioBinding;

bool HasMusicText(ui_apps::DesktopShell& shell, std::string_view text) noexcept
{
    shell.Render(sys::detail::ResolveSystemPsramWorkspace()->FramebufferPixels());
    const auto& tree = shell.LastUiTree();
    for (std::uint16_t i = 0; i < tree.NodeCount(); ++i)
    {
        const auto& n = tree.Node(i);
        if (tree.TextOf(n.text0) == text || tree.TextOf(n.text1) == text)
            return true;
    }
    return false;
}

void VerifyEmptyMusic(ui_apps::DesktopShell& shell, ui_apps::DesktopShellLiveContext& live) noexcept
{
    shell.OpenApp(ui_apps::ActiveAppId::MediaPlayer, 1000);
    Check(!live.media->Deck().TrackCount() && HasMusicText(shell, "No tracks in /sd/music") &&
              !HasMusicText(shell, "Last Light"),
          "Empty mounted SD without seeded music");
    shell.ReturnHome();
}

void TaggedWave(sys::TDeckStorageClock& clock) noexcept
{
    // Odd INAM with pad, after audio data, and 8000 samples of real PCM16.
    std::array<std::uint8_t, 44 + 16000 + 48> file{};
    audio::WavReader::EncodePcm16Header(8000, 1, 16000, std::span{file}.first<44>());
    fnd::write_little_endian_u32(file.data() + 4, file.size() - 8);
    auto* info = file.data() + 16044;
    std::memcpy(info, "LIST", 4);
    fnd::write_little_endian_u32(info + 4, 40);
    std::memcpy(info + 8, "INFO", 4);
    const char* ids[] = {"INAM", "IART", "IPRD"};
    const char* values[] = {"Sun", "Ada", "One"};
    for (unsigned i = 0; i < 3; ++i)
    {
        auto* field = info + 12 + 12 * i;
        std::memcpy(field, ids[i], 4);
        field[4] = 3;
        std::memcpy(field + 8, values[i], 3);
    }
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/music/sun.WAV", file).is_ok(), "Tagged WAV");
}

void TaggedMp3(sys::TDeckStorageClock& clock) noexcept
{
    std::array<std::uint8_t, 52 + 192 + 128> file{'I', 'D', '3', 3};
    file[9] = 42;
    const char* ids[] = {"TIT2", "TPE1", "TALB"};
    const char* values[] = {"Day", "Ada", "Two"};
    for (unsigned i = 0; i < 3; ++i)
    {
        auto* frame = file.data() + 10 + 14 * i;
        std::memcpy(frame, ids[i], 4);
        frame[7] = 4;
        frame[10] = 3;
        std::memcpy(frame + 11, values[i], 3);
    }
    auto* pcm = file.data() + 52;
    pcm[0] = 255;
    pcm[1] = 251;
    pcm[2] = 84;
    pcm[3] = 196;
    auto* tag = pcm + 192;
    std::memcpy(tag, "TAGOld", 6);
    std::memcpy(tag + 33, "Bex", 3);
    std::memcpy(tag + 63, "One", 3);
    Check(
        sys::detail::WriteVfsFileHelper(clock, "/sd/music/day.mp3", file).is_ok() &&
            sys::detail::WriteVfsFileHelper(clock, "/sd/music/old.mp3", std::span{file}.subspan(52))
                .is_ok(),
        "MP3 tags");
    file[3] = 4;
    file[17] = 127; // Framing corruption must not overrun the tag or lose ID3v1 fallback.
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/music/bad.mp3", file).is_ok(), "Damaged tag");
}

void TaggedFlac(sys::TDeckStorageClock& clock) noexcept
{
    std::array<std::uint8_t, 112> file{'f', 'L', 'a', 'C', 0, 0, 0, 34, 0, 16, 0, 16};
    fnd::write_big_endian_u64(file.data() + 18, (8000ULL << 44U) | (15ULL << 36U) | 16U);
    file[42] = 132;
    file[50] = 3;
    std::size_t pos = 54;
    for (std::string_view tag : {"TITLE=Air", "artist=Cyd", "ALBUM=Two"})
    {
        file[pos] = static_cast<std::uint8_t>(tag.size());
        std::memcpy(file.data() + pos + 4, tag.data(), tag.size());
        pos += tag.size() + 4;
    }
    file[45] = static_cast<std::uint8_t>(pos - 46);
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/music/track.flac", file).is_ok(),
          "FLAC comments");
}

void VerifyMemoFiles(sys::TDeckStorageClock& clock, sys::TDeckRadioAudioPump& pump,
                     LiveAudio& media) noexcept
{
    std::array<std::uint8_t, 48> old{};
    audio::WavReader::EncodePcm16Header(16000, 1, 4, std::span{old}.first<44>());
    old[44] = 17;
    constexpr auto path = "/sd/recordings/Memo_19.wav";
    Check(sys::detail::WriteVfsFileHelper(clock, path, old).is_ok() &&
              media.ScanRecordings().is_ok() && media.RecordingCount() == 1,
          "List saved memo");
    Check(media.StartMemoRecording("Memo_19").code() == fnd::StatusCode::AlreadyExists,
          "Exclusive create");
    const auto started = media.StartNextMemo();
    Check(started.is_ok() && pump.IsRecording() && media.Deck().ActiveMemoLabel() == "Memo_20",
          "Start next memo");
    if (!started.is_ok())
        return;
    std::array<std::int16_t, 256U> pcm{};
    pcm.fill(1024);
    Check(pump.AudioIn().PushRxDmaSamples(pcm).is_ok(), "Feed PCM");
    pump.PumpAudio(4000);
    media.Refresh();
    Check(media.Deck().RecordedDurationMs() == 16 && media.VuMeter().RmsLevel() == 1024,
          "Sample clock and VU");
    Check(media.StopMemoRecording().is_ok() && !pump.IsRecording() && media.RecordingCount() == 2,
          "Finalize and rescan");
    const auto* rec = media.RecordingAt(1);
    if (!rec)
        return;
    Check(rec->durationMs == 16 && rec->path.view() == "/sd/recordings/Memo_20.wav",
          "New recording metadata");
    std::array<std::uint8_t, 556> bytes{};
    std::size_t size = 0;
    Check(sys::detail::ReadVfsFileHelper(clock, rec->path.view(), bytes, size).is_ok() &&
              size == 556 && fnd::read_little_endian_u32(bytes.data() + 40) == 512 &&
              bytes[45] == 4,
          "Saved header and PCM");
    Check(media.ApplyVolumeMute(50U, false).is_ok(), "Apply media gain");
    Check(media.PlayMemo(1).is_ok() && pump.IsPlaying(), "Start saved recording");
    pump.PumpAudio(4100);
    Check(pump.LastRmsLevel() == 512, "Memo audio decoded with 50 percent gain");
    Check(media.DeleteMemo(1).is_ok() && !pump.IsPlaying() && media.RecordingCount() == 1,
          "Stop and unlink");
    Check(sys::detail::ReadVfsFileHelper(clock, path, bytes, size).is_ok() && size == 48 &&
              bytes[44] == 17,
          "Original memo intact");
    Check(media.StartNextMemo().is_ok() && !media.StopMemoRecording().is_ok() &&
              media.ScanRecordings().is_ok() && media.RecordingCount() == 1,
          "Reject empty capture");
    Check(media.StartNextMemo().is_ok(), "Start without injected samples");
    pump.PumpAudio(5000);
    pump.PumpAudio(7001);
    media.Refresh();
    Check(!pump.IsRecording() && media.TakeError().code() == fnd::StatusCode::DeviceOffline &&
              media.ScanRecordings().is_ok() && media.RecordingCount() == 1,
          "Missing microphone times out cleanly");
}

void VerifyMediaFiles(sys::TDeckStorageClock& clock, sys::TDeckRadioAudioPump& pump,
                      LiveAudio& media) noexcept
{
    TaggedWave(clock);
    TaggedMp3(clock);
    TaggedFlac(clock);
    Check(media.ScanMusicLibrary().is_ok() && media.Deck().TrackCount() == 9,
          "Tagged library rescan");
    std::size_t found = 0;
    for (std::size_t i = 0; i < media.Deck().TrackCount(); ++i)
    {
        const auto& f = *media.SongAt(i);
        const auto title = f.title.view(), artist = f.artist.view(), album = f.album.view();
        if (title == "Sun" && artist == "Ada" && album == "One" && f.durationMs == 1000)
        {
            ++found;
            Check(media.SelectTrack(i).is_ok() && media.PlayCurrent().is_ok(), "Select WAV");
            pump.PumpAudio(2010);
            media.Refresh();
            const auto pos = media.Deck().PositionMs();
            Check(pos > 0 && pos < 1000 && media.PauseCurrent().is_ok(),
                  "Sample based progress and pause");
            pump.PumpAudio(2100);
            Check(media.PlayCurrent().is_ok() && pump.Progress().positionMs == pos,
                  "Resume in place");
            Check(media.SeekMs(600).is_ok() && pump.Progress().positionMs == 600, "Live seek");
            Check(media.StopCurrent().is_ok(), "Stop WAV");
        }
        if (title == "Day" && artist == "Ada" && album == "Two")
            ++found;
        if (title == "Old" && artist == "Bex" && album == "One")
            ++found;
        if (title == "Air" && artist == "Cyd" && album == "Two")
            ++found;
    }
    Check(found == 5, "RIFF INFO, ID3v2 over v1, malformed fallback, Vorbis tags");
    VerifyMemoFiles(clock, pump, media);
}

void VerifyMedia(sys::TDeckRuntimeAssembly& assembly, ui_apps::DesktopShellLiveContext& live,
                 sys::TDeckStorageClock& clock, ui_apps::DesktopShell& shell) noexcept
{
    VerifyEmptyMusic(shell, live);
    VerifyAudio(assembly, live, clock);
    VerifyMediaFiles(clock, *assembly.RadioAudio(), *live.media);
}
