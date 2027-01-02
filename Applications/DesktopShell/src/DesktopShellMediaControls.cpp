/* Gearbox6 OS — DesktopShellMediaControls.cpp */
#include "DesktopShellMediaState.hpp"

namespace gbx::apps::desktop_shell::views::media_detail
{
using K = ShellKey;
using u8 = std::uint8_t;
using Code = foundation::StatusCode;

void SeekTo(MediaViewState& st, std::uint32_t ms) noexcept
{
    st.error = st.media ? st.media->SeekMs(ms) : st.deck.SeekMs(ms);
}

void SetVolume(MediaViewState& st, u8 pct) noexcept
{
    if (st.media)
        st.error = st.media->ApplyVolumeMute(pct, st.CurrentDeck().IsMuted());
    else
        st.deck.SetVolume(pct);
    st.volumePct = st.CurrentDeck().VolumePercent();
}

void HandlePlayingInput(MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    auto* media = st.media;
    const auto& deck = st.CurrentDeck();
    if (ev.key == K::Enter)
    {
        const bool playing = deck.GetPlaybackState() == PlaybackState::Playing;
        st.error = media ? (playing ? media->PauseCurrent() : media->PlayCurrent())
                         : (playing ? st.deck.Pause() : st.deck.Play());
    }
    else if (ev.key == K::Right || ev.key == K::Left)
    {
        const bool forward = ev.key == K::Right;
        st.error = media ? (forward ? media->NextTrack() : media->PrevTrack())
                         : (forward ? st.deck.NextTrack() : st.deck.PreviousTrack());
    }
    else if (ev.key == K::Up || ev.key == K::Down)
        SetVolume(st, u8(std::clamp<int>(st.volumePct + (ev.key == K::Up ? 5 : -5), 0, 100)));
    else if (ev.key == K::Char && (ev.ascii == '[' || ev.ascii == ']'))
    {
        const auto pos = deck.PositionMs();
        SeekTo(st, ev.ascii == ']' ? std::min<std::uint32_t>(pos, UINT32_MAX - 10000U) + 10000U
                                   : pos - std::min<std::uint32_t>(pos, 10000U));
    }
}

constexpr std::int8_t curves[6][5]{{0, 0, 0, 0, 0}, {6, 3, 0, 2, 4},   {3, 2, 1, 3, 2},
                                   {2, 0, 2, 3, 1}, {-1, 2, 4, 2, -1}, {5, 2, -2, 3, 6}};

void IdentifyPreset(MediaViewState& st) noexcept
{
    st.eqPreset = static_cast<u8>(kPresetLabels.size());
    for (u8 i = 0; i < kPresetLabels.size(); ++i)
    {
        if (std::equal(st.dbValues.begin(), st.dbValues.end(), curves[i]))
        {
            st.eqPreset = i;
            break;
        }
    }
}

void SetBand(MediaViewState& st, u8 band, std::int8_t gain) noexcept
{
    if (band >= 5U)
        return;
    gain = std::clamp<std::int8_t>(gain, -12, 12);
    if (st.media)
    {
        st.error = st.media->SetEqBand(band, gain);
        if (!st.error.is_ok())
            return;
    }
    st.dbValues[band] = gain;
    IdentifyPreset(st);
}

void HandleEqInput(MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == K::Char && (ev.ascii == 'e' || ev.ascii == 'E'))
    {
        st.editEq = !st.editEq;
        st.focusBand = st.editEq ? 0U : u8(st.eqPreset % kPresetLabels.size());
        return;
    }
    if (st.editEq)
    {
        if (ev.key == K::Left || ev.key == K::Right)
            st.focusBand = u8((st.focusBand + (ev.key == K::Right ? 1U : 4U)) % 5U);
        else if (ev.key == K::Up || ev.key == K::Down)
            SetBand(st, st.focusBand,
                    std::int8_t(st.dbValues[st.focusBand] + (ev.key == K::Up ? 1 : -1)));
        return;
    }
    if (ev.key == K::Up || ev.key == K::Down)
        st.focusBand = u8((st.focusBand + (ev.key == K::Down ? 1U : 5U)) % 6U);
    else if (ev.key == K::Enter || (ev.key == K::Char && (ev.ascii == 'p' || ev.ascii == 'P')))
    {
        for (u8 i = 0; i < 5; ++i)
        {
            SetBand(st, i, curves[st.focusBand][i]);
            if (!st.error.is_ok())
                return;
        }
        st.eqPreset = st.focusBand;
    }
}

void HandleVoiceInput(MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    const u8 buttons = st.media ? 4 : 3;
    const auto count = st.MemoCount();
    if (ev.key == K::Left || ev.key == K::Right)
    {
        st.recBtnFocus = u8((st.recBtnFocus + (ev.key == K::Right ? 1 : buttons - 1)) % buttons);
        return;
    }
    if (ev.key == K::Up || ev.key == K::Down)
    {
        if (count)
            st.memoCursor = (st.memoCursor + (ev.key == K::Up ? count - 1 : 1)) % count;
        return;
    }
    if (ev.key == K::Char && (ev.ascii == 'r' || ev.ascii == 'R'))
        st.recBtnFocus = 0;
    else if (st.media && (ev.key == K::Backspace ||
                          (ev.key == K::Char && (ev.ascii == 'd' || ev.ascii == 'D'))))
        st.recBtnFocus = 3;
    else if (ev.key != K::Enter)
        return;
    const bool recording = st.CurrentDeck().GetRecorderState() == RecorderState::Recording;
    if (st.recBtnFocus == 0)
    {
        if (recording)
            return;
        if (st.media)
            st.error = st.media->StartNextMemo();
        else
        {
            std::array<char, 24> buf{};
            auto label = foundation::BufferWriter{buf}
                             .write("Memo_0")
                             .write_u64(st.recSeq++)
                             .write(".wav")
                             .view();
            st.error = st.deck.StartRecording(label, kSdFreeBytes);
        }
        if (st.error.is_ok())
            st.recElapsedMs = 0;
    }
    else if (st.recBtnFocus == 1)
    {
        if (st.media)
            st.error = recording ? st.media->StopMemoRecording() : st.media->StopCurrent();
        else if (recording)
        {
            PushMemoRecord(st, st.deck.ActiveMemoLabel(), st.recElapsedMs);
            st.error = st.deck.StopRecording();
        }
        st.memoCursor = st.MemoCount() ? st.MemoCount() - 1U : 0U;
    }
    else if (!count)
        st.error = Code::NotFound;
    else if (recording)
        st.error = Code::Busy;
    else if (st.recBtnFocus == 3)
        st.confirmDelete = true;
    else if (st.media)
        st.error = st.media->PlayMemo(st.memoCursor);
    else
    {
        st.tab = kTabPlaying;
        st.error = st.deck.Play();
    }
}

static bool TapLibrary(DesktopShell& sh, const MediaViewState& st, int y,
                       std::uint64_t nowMs) noexcept
{
    if (y < 26 || y >= 206)
        return true;
    const auto row = st.FirstRow(sh.ActiveCursor()) + static_cast<std::size_t>((y - 26) / 30);
    if (row < (st.liveMode ? st.rowCount : 6U))
    {
        sh.SetActiveCursor(row);
        sh.HandleInput({K::Enter, '\0', true}, nowMs);
    }
    return true;
}

bool MediaTouch(DesktopShell& sh, const api::input::TouchGestureEvent& g,
                std::uint64_t nowMs) noexcept
{
    using Gesture = api::input::TouchGestureKind;
    const bool tap = g.kind == Gesture::Tap || g.kind == Gesture::DoubleTap;
    auto* st = sh.ActiveStateAs<MediaViewState>();
    if (!st || (!tap && g.kind != Gesture::DragStep))
        return false;
    if ((st->liveMode && !st->media) || st->confirmDelete || sh.ActiveDetailOpen())
        return true;
    const int x = g.x, y = g.y;
    auto key = [&](K k, char c = '\0') noexcept { sh.HandleInput({k, c, true}, nowMs); };
    if (st->tab == kTabLibrary)
        return tap && TapLibrary(sh, *st, y, nowMs);
    if (tap && y >= 22 && y <= 45 && !(st->liveMode && st->tab == kTabEq))
    {
        st->tab = u8(std::clamp<int>(x / 80, 0, 3));
        sh.SetActiveCursor(0U);
        return true;
    }
    if (st->tab == kTabPlaying)
    {
        if (y >= 132 && y <= 163 && x >= 44 && x <= 276)
        {
            if (auto tr = st->CurrentDeck().CurrentTrack())
                SeekTo(*st, static_cast<std::uint32_t>(
                                tr->durationMs * std::uint64_t(std::clamp(x - 56, 0, 208)) / 208U));
        }
        else if (y >= 164 && y < 216 && x < 82)
            SetVolume(*st, u8(std::clamp((x - 30) * 100 / 42, 0, 100)));
        else if (tap && y >= 164 && y < 216 && x <= 236)
            key(x < 135 ? K::Left : x <= 185 ? K::Enter : K::Right);
        else
            return tap;
    }
    else if (st->tab == kTabEq)
    {
        if (!st->editEq && tap)
        {
            const auto row = u8(std::clamp<int>((y - 28) / 30, 0, 5));
            const bool again = st->eqPreset == row;
            st->focusBand = row;
            key(K::Enter);
            if (again)
                key(K::Char, 'e');
        }
        else if (st->editEq && tap && y < 62)
            key(K::Char, 'e');
        else if (x >= 34 && y >= 74)
        {
            st->editEq = true;
            st->focusBand = u8(std::clamp<int>((x - 35) / 55, 0, 4));
            SetBand(*st, st->focusBand, std::int8_t(std::clamp<int>(12 - (y - 84) / 4, -12, 12)));
        }
    }
    else if (tap && y >= 78 && y < 122)
    {
        st->recBtnFocus = st->media ? u8(std::clamp<int>((x - 10) / 76, 0, 3))
                                    : u8(x < 112   ? 0
                                         : x < 208 ? 1
                                                   : 2);
        key(K::Enter);
    }
    else if (tap && y >= 152 && y < 204)
    {
        const auto index = st->FirstMemo() + static_cast<std::size_t>((y - 152) / 26);
        if (index < st->MemoCount())
            st->memoCursor = index;
    }
    else
        return tap;
    return true;
}
} // namespace gbx::apps::desktop_shell::views::media_detail
