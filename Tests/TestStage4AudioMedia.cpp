/* Gearbox6 OS — TestStage4AudioMedia.cpp */
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"
#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"
#include <array>
#include <cassert>

namespace
{
using namespace gbx::apps::media_player;
using namespace gbx::apps::desktop_shell;
using K = ShellKey;
using gbx::foundation::Status;
using gbx::foundation::StatusCode;

struct Port final : IMediaAudioPort
{
    AudioProgress progress{};
    unsigned starts{}, resumes{};
    std::uint8_t volume{};
    std::array<std::int8_t, 5> gains{};
    bool deleted{}, fail{}, empty{};
    gbx::foundation::StaticString<127> current{};
    gbx::foundation::Expected<std::size_t>
    ListAudioDirectory(std::string_view path, std::span<MediaLibraryFile> files) noexcept override
    {
        const bool memos = path == "/sd/recordings";
        const std::size_t count = empty ? 0U : memos ? (deleted ? 0U : 1U) : 8U;
        assert(files.size() >= count);
        for (std::size_t i = 0; i < count; ++i)
        {
            auto& f = files[i];
            f = {};
            if (memos)
            {
                f.path.assign("/sd/recordings/note.wav");
                f.title.assign("note.wav");
                f.durationMs = 1600;
                continue;
            }
            f.title.assign("Song ");
            f.title.append_unsigned(i);
            f.path.assign("/sd/music/");
            f.path.append(f.title.view());
            f.path.append(".wav");
            f.artist.assign(i % 2 ? "Beta" : "Alpha");
            f.album.assign(i >= 4 ? "Two" : "One");
            f.durationMs = 2000000;
        }
        return count;
    }
    std::uint64_t QuerySdFreeBytes() const noexcept override { return 2U * 1024U * 1024U; }
    Status StartPlayback(std::string_view path, std::uint32_t ms) noexcept override
    {
        if (fail)
            return StatusCode::InputOutputError;
        ++starts;
        current.assign(path);
        progress.playing = true;
        progress.positionMs = ms;
        return {};
    }
    Status ResumePlayback() noexcept override
    {
        ++resumes;
        progress.playing = true;
        return {};
    }
    Status PausePlayback() noexcept override
    {
        progress.playing = false;
        return {};
    }
    Status StopPlayback() noexcept override
    {
        progress.playing = false;
        return {};
    }
    AudioProgress Progress() const noexcept override { return progress; }
    Status SetOutputVolume(std::uint8_t pct, bool) noexcept override
    {
        if (fail)
            return StatusCode::DeviceOffline;
        volume = pct;
        return {};
    }
    Status SetEqBandGainDb(std::size_t band, std::int8_t db) noexcept override
    {
        if (fail)
            return StatusCode::DeviceOffline;
        gains[band] = db;
        return {};
    }
    Status StartRecording(std::string_view) noexcept override
    {
        progress.recording = true;
        return {};
    }
    Status StopRecording() noexcept override
    {
        progress.recording = false;
        return {};
    }
    Status DeleteRecording(std::string_view path) noexcept override
    {
        assert(path == "/sd/recordings/note.wav");
        deleted = true;
        return {};
    }
};

struct Harness
{
    DesktopShell shell{};
    DesktopShellLiveContext ctx{};
    Port port{};
    MediaDeckModel deck{};
    MediaLiveAudioBinding media{deck, port};
    std::array<std::uint16_t, DesktopShell::kFramebufferPixels> pixels{};
    std::uint64_t now = 100;
    Harness()
    {
        ctx.media = &media;
        shell.BindLiveContext(&ctx);
        Open();
    }
    void Open() { shell.OpenApp(ActiveAppId::MediaPlayer, ++now); }
    void Key(K key, char c = 0) { shell.HandleInput({key, c, true}, ++now); }
    void Tap(std::int16_t x, std::int16_t y)
    {
        shell.HandleTouchGesture({gbx::api::input::TouchGestureKind::Tap, x, y, x, y, 0, 0}, ++now);
    }
    bool Has(std::string_view text)
    {
        shell.Render(pixels);
        const auto& tree = shell.LastUiTree();
        for (std::uint16_t i = 0; i < tree.NodeCount(); ++i)
            if (tree.TextOf(tree.Node(i).text0) == text)
                return true;
        return false;
    }
    void Row(std::size_t i)
    {
        shell.SetActiveCursor(i);
        Key(K::Enter);
    }
};

void Browse(Harness& h)
{
    assert(h.Has("Artists") && h.Has("Albums") && h.Has("All songs"));
    h.Row(0);
    assert(h.Has("Alpha") && h.Has("Beta"));
    h.Row(1);
    assert(h.Has("Song 1") && !h.Has("Song 0"));
    h.Key(K::Back);
    h.Key(K::Back);
    h.Row(1);
    assert(h.Has("One") && h.Has("Two"));
    h.Row(1);
    assert(h.Has("Song 4") && !h.Has("Song 3"));
    h.Key(K::Back);
    h.Key(K::Back);
    h.Row(2);
    h.deck.SetShuffle(true);
    h.Row(7);
    assert(h.deck.CurrentTrackIndex() == 7 && h.port.current.view() == "/sd/music/Song 7.wav");
    h.Key(K::Back);
    h.shell.SetActiveCursor(7);
    assert(h.Has("Song 2") && !h.Has("Song 0"));
    h.Tap(52, 40);
    assert(h.deck.CurrentTrackIndex() == 2 && h.port.current.view() == "/sd/music/Song 2.wav");
    h.deck.SetShuffle(false);
}

void Transport(Harness& h)
{
    h.port.progress.positionMs = 1500000U;
    h.media.Refresh();
    h.shell.Tick(++h.now);
    assert(h.deck.PositionMs() == 1500000U);
    h.Key(K::Enter);
    const auto opens = h.port.starts;
    h.Key(K::Enter);
    assert(h.port.resumes == 1 && h.port.starts == opens);
    h.Key(K::Char, '[');
    assert(h.port.progress.positionMs == 1490000U);
    h.Tap(160, 145);
    assert(h.port.progress.positionMs == 1000000U);
    h.Key(K::Left);
    assert(h.deck.PositionMs() == 0 && h.deck.CurrentTrackIndex() == 2);
    h.Key(K::Left);
    assert(h.deck.CurrentTrackIndex() == 1);
    h.Key(K::Right);
    assert(h.deck.CurrentTrackIndex() == 2);
    h.port.progress.playing = false;
    h.media.Refresh();
    assert(h.deck.CurrentTrackIndex() == 3 && h.port.progress.playing);
    h.Key(K::Up);
    assert(h.port.volume == 80);
    h.Tap(51, 188);
    assert(h.port.volume == 50);
    h.Key(K::Tab);
    h.Key(K::Up);
    h.Key(K::Enter);
    assert((h.port.gains == std::array<std::int8_t, 5>{5, 2, -2, 3, 6}));
    h.Key(K::Char, 'e');
    h.Tap(62, 84);
    assert(h.port.gains[0] == 12);
    h.Key(K::Right);
    h.Key(K::Down);
    assert(h.port.gains[1] == 1);
    h.port.fail = true;
    assert(!h.media.ApplyVolumeMute(95, false).is_ok() && h.deck.VolumePercent() == 50);
    assert(!h.media.SetEqBand(0, -4).is_ok() && h.media.EqBandDb(0) == 12);
    assert(!h.media.NextTrack().is_ok() && h.deck.GetPlaybackState() == PlaybackState::Stopped);
    h.port.fail = false;
}

void Voice(Harness& h)
{
    h.Key(K::Back);
    h.Key(K::Back);
    h.Row(3);
    h.Key(K::Char, 'r');
    assert(h.port.progress.recording);
    h.Key(K::Right);
    h.Key(K::Enter);
    assert(!h.port.progress.recording);
    h.Key(K::Right);
    h.Key(K::Enter);
    assert(h.port.current.view() == "/sd/recordings/note.wav");
    h.Key(K::Backspace);
    h.Key(K::Enter);
    assert(!h.port.deleted);
    h.Key(K::Backspace);
    h.Key(K::Down);
    h.Key(K::Enter);
    assert(h.port.deleted && !h.port.progress.playing && !h.media.RecordingCount());
    h.shell.ReturnHome();
    h.port.empty = true;
    h.Open();
    assert(h.Has("No tracks in /sd/music") && !h.Has("Last Light"));
    h.shell.ReturnHome();
    h.ctx.media = nullptr;
    h.Open();
    assert(h.Has("Media service unavailable") && !h.Has("Last Light"));
}

void Capture()
{
    using namespace gbx::hardware::realizations;
    alignas(16) std::array<std::uint8_t, 4096U> arena{};
    Esp32S3I2sAudioInput rx{};
    assert(rx.BindRxDmaArena(arena).is_ok() && rx.initialize().is_ok());
    std::array<std::int16_t, 1> frame{};
    assert(rx.read_samples(frame).value() == 0);
    auto& slot = const_cast<I2sDmaDescriptor&>(rx.RxDescriptors()[0]);
    arena[0] = 17;
    arena[2] = 21;
    slot.ConfigureTransfer(2048, 4, true, false);
    assert(rx.read_samples(frame).value() == 1 && frame[0] == 17 && !slot.IsDmaOwned());
    assert(rx.read_samples(frame).value() == 1 && frame[0] == 21 && slot.IsDmaOwned());
    assert(rx.read_samples(frame).value() == 0);
}
} // namespace

int main()
{
    Harness harness{};
    Browse(harness);
    Transport(harness);
    Voice(harness);
    Capture();
}
