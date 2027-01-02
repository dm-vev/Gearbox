/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project | Layer 4: DesktopShellMediaView.cpp
 */
#include "DesktopShellMediaState.hpp"

#include <algorithm>
#include <array>

#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"

namespace gbx::apps::desktop_shell::views::media_detail
{
bool InitLiveMediaDeck(DesktopShell& shell, MediaViewState& st) noexcept;
void PushMemoRecord(MediaViewState& st, std::string_view label, std::uint32_t durMs) noexcept;
void StartFreshRecording(DesktopShell& shell, MediaViewState& st) noexcept;
} // namespace gbx::apps::desktop_shell::views::media_detail

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace media_detail;
using K = ShellKey;
using u8 = std::uint8_t;
using i32 = std::int32_t;
using sz = std::size_t;

void SyncDeck(DesktopShell& sh, MediaViewState& st) noexcept
{
    if (auto* c = sh.LiveContext(); c != nullptr && c->media != nullptr)
    {
        st.deck = c->media->Deck();
    }
}

void HandleLibraryInput(DesktopShell& sh, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    auto* ctx = sh.LiveContext();
    const bool live = ctx != nullptr && ctx->media != nullptr;
    const sz trk = live ? ctx->media->Deck().TrackCount() : 0U, rc = live ? trk + 1U : 6U;
    if (ev.key == K::Up || ev.key == K::Down)
    {
        return StepCursor(sh, ev.key, rc);
    }
    if (ev.key == K::Left || ev.key == K::Right)
    {
        st.tab = u8((st.tab + (ev.key == K::Right ? 1U : kTabCount - 1U)) % kTabCount);
        return sh.SetActiveCursor(0U);
    }
    if (ev.key != K::Enter)
    {
        return;
    }
    const sz cur = std::min(sh.ActiveCursor(), rc - 1U);
    if (live)
    {
        if (cur >= trk)
        {
            return static_cast<void>(st.tab = kTabVoice);
        }
        for (sz g = 0U; g < trk && ctx->media->Deck().CurrentTrackIndex() != cur; ++g)
        {
            (void)ctx->media->Deck().NextTrack();
        }
        return (void)ctx->media->PlayCurrent(), SyncDeck(sh, st),
               static_cast<void>(st.tab = kTabPlaying);
    }
    st.tab = (cur == 5U) ? kTabVoice : kTabPlaying;
    if (st.tab == kTabPlaying && st.deck.GetPlaybackState() != PlaybackState::Playing)
    {
        (void)st.deck.Play();
    }
}

void HandlePlayingInput(DesktopShell& sh, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    auto* ctx = sh.LiveContext();
    const bool live = ctx != nullptr && ctx->media != nullptr;
    if (ev.key == K::Enter)
    {
        const bool p = st.deck.GetPlaybackState() == PlaybackState::Playing;
        live
            ? ((void)(p ? ctx->media->PauseCurrent() : ctx->media->PlayCurrent()), SyncDeck(sh, st))
            : (void)(p ? st.deck.Pause() : st.deck.Play());
    }
    else if (ev.key == K::Right || ev.key == K::Left)
    {
        const bool f = ev.key == K::Right;
        live ? ((void)(f ? ctx->media->NextTrack() : ctx->media->PrevTrack()), SyncDeck(sh, st))
             : (void)(f ? st.deck.NextTrack() : st.deck.PreviousTrack());
    }
    else if (ev.key == K::Up || ev.key == K::Down)
    {
        st.volumePct = u8(std::clamp<i32>(i32(st.volumePct) + (ev.key == K::Up ? 5 : -5), 0, 100));
        st.deck.SetVolume(st.volumePct);
        live ? (void)ctx->media->ApplyVolumeMute(st.volumePct, st.deck.IsMuted()) : void();
    }
    else if (ev.key == K::Char && (ev.ascii == '[' || ev.ascii == ']'))
    {
        const std::uint32_t pos = st.deck.PositionMs();
        const std::uint32_t tgt =
            ev.ascii == ']' ? pos + 10000U : (pos > 10000U ? pos - 10000U : 0U);
        if (live)
        {
            (void)ctx->media->Deck().SeekMs(tgt);
            ctx->media->Deck().GetPlaybackState() == PlaybackState::Playing
                ? (void)ctx->media->PlayCurrent()
                : void();
            SyncDeck(sh, st);
        }
        else
        {
            (void)st.deck.SeekMs(tgt);
        }
    }
}

void HandleEqInput(DesktopShell& sh, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    static constexpr std::int8_t kC[6][5]{{0, 0, 0, 0, 0}, {6, 3, 0, 2, 4},   {3, 2, 1, 3, 2},
                                          {2, 0, 2, 3, 1}, {-1, 2, 4, 2, -1}, {5, 2, -2, 3, 6}};
    auto* ctx = sh.LiveContext();
    const bool live = ctx != nullptr && ctx->media != nullptr;
    if (ev.key == K::Char && (ev.ascii == 'e' || ev.ascii == 'E'))
    {
        return static_cast<void>(st.focusBand = st.focusBand >= 5U ? st.eqPreset : 5U);
    }
    if (st.focusBand >= 5U)
    {
        const u8 b = u8(st.focusBand - 5U);
        if (ev.key == K::Left || ev.key == K::Right)
        {
            st.focusBand = u8(5U + (b + (ev.key == K::Right ? 1U : 4U)) % 5U);
        }
        else if (ev.key == K::Up || ev.key == K::Down)
        {
            st.dbValues[b] = std::int8_t(
                std::clamp<i32>(i32(st.dbValues[b]) + (ev.key == K::Up ? 1 : -1), -12, 12));
            live ? (void)ctx->media->SetEqBand(b, st.dbValues[b]) : void();
        }
        return;
    }
    if (ev.key == K::Up || ev.key == K::Down)
    {
        st.focusBand = u8((st.focusBand + (ev.key == K::Down ? 1U : 5U)) % 6U);
    }
    else if (ev.key == K::Enter || (ev.key == K::Char && (ev.ascii == 'p' || ev.ascii == 'P')))
    {
        st.eqPreset = u8(st.focusBand % 6U);
        for (sz i = 0U; i < 5U; ++i)
        {
            st.dbValues[i] = kC[st.eqPreset][i];
            live ? (void)ctx->media->SetEqBand(i, st.dbValues[i]) : void();
        }
    }
}

void HandleVoiceInput(DesktopShell& sh, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    auto* ctx = sh.LiveContext();
    const bool live = ctx != nullptr && ctx->media != nullptr;
    if (ev.key == K::Left || ev.key == K::Right)
    {
        st.recBtnFocus = u8((st.recBtnFocus + (ev.key == K::Right ? 1U : 2U)) % 3U);
    }
    else if (ev.key == K::Char && (ev.ascii == 'r' || ev.ascii == 'R'))
    {
        StartFreshRecording(sh, st);
    }
    else if (ev.key == K::Enter)
    {
        const RecorderState rs = st.deck.GetRecorderState();
        st.recBtnFocus == 0U
            ? (rs == RecorderState::Paused ? (void)st.deck.ResumeRecording(kSdFreeBytes)
                                           : StartFreshRecording(sh, st))
        : (st.recBtnFocus == 1U && rs != RecorderState::Idle)
            ? (PushMemoRecord(st, st.deck.ActiveMemoLabel(), st.recElapsedMs),
               live ? (void)ctx->media->StopMemoRecording() : void(), (void)st.deck.StopRecording())
        : st.recBtnFocus == 2U ? (st.tab = kTabPlaying, (void)st.deck.Play(),
                                  live ? (void)ctx->media->PlayCurrent() : void())
                               : void();
    }
}
} // namespace

void InitMediaView(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    auto* st = sh.EmplaceActiveState<MediaViewState>();
    st->lastTickMs = nowMs;
    if (InitLiveMediaDeck(sh, *st))
    {
        return sh.SetActiveCursor(0U);
    }
    for (const auto& tr : kSeedTracks)
    {
        (void)st->deck.EnqueueTrack(tr.title, "/sd/music/track.flac", tr.durationMs);
    }
    st->deck.SetVolume(st->volumePct), (void)st->deck.Play(), (void)st->deck.SeekMs(102000U);
    PushMemoRecord(*st, "Memo_012.wav", 48000U), PushMemoRecord(*st, "Field_note.wav", 131000U);
    sh.SetActiveCursor(0U);
}

void HandleMediaInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = sh.ActiveStateAs<MediaViewState>();
    if (!st)
    {
        return;
    }
    if (sh.ActiveDetailOpen())
    {
        return (ev.key == K::Up || ev.key == K::Down) ? StepCursor(sh, ev.key, kTabCount)
               : ev.key == K::Enter
                   ? (st->tab = u8(sh.ActiveCursor() % kTabCount), sh.SetActiveDetailOpen(false),
                      sh.SetActiveCursor(0U))
                   : ((ev.key == K::Menu || ev.key == K::Back) ? sh.SetActiveDetailOpen(false)
                                                               : void());
    }
    if (ev.key == K::Back || ev.key == K::Menu || ev.key == K::Tab)
    {
        return ev.key == K::Back
                   ? sh.ReturnHome()
                   : (ev.key == K::Menu
                          ? (sh.SetActiveDetailOpen(true), sh.SetActiveCursor(st->tab))
                          : (st->tab = u8((st->tab + 1U) % kTabCount), sh.SetActiveCursor(0U)));
    }
    (st->tab == kTabLibrary)   ? HandleLibraryInput(sh, *st, ev)
    : (st->tab == kTabPlaying) ? HandlePlayingInput(sh, *st, ev)
    : (st->tab == kTabEq)      ? HandleEqInput(sh, *st, ev)
                               : HandleVoiceInput(sh, *st, ev);
}

void TickMediaView(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    auto* st = sh.ActiveStateAs<MediaViewState>();
    if (!st)
    {
        return;
    }
    const auto dt = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(nowMs > st->lastTickMs ? nowMs - st->lastTickMs : 16ULL, 200ULL));
    st->lastTickMs = nowMs, st->animTickMs += dt;
    if (auto* ctx = sh.LiveContext(); ctx != nullptr && ctx->media != nullptr)
    {
        ctx->media->Deck().AdvanceMs(dt), st->deck = ctx->media->Deck();
        st->vuLevel = ctx->media->VuMeter().LevelSegments(19U);
        st->recElapsedMs += (st->deck.GetRecorderState() == RecorderState::Recording) ? dt : 0U;
        return;
    }
    st->deck.AdvanceMs(dt);
    if (st->deck.GetRecorderState() == RecorderState::Recording)
    {
        st->recElapsedMs += dt;
        const auto lvl = static_cast<std::uint16_t>(220U + ((st->animTickMs * 7U + 131U) % 680U));
        st->vuLevel = u8(std::clamp<std::uint32_t>(lvl / 48U, 4U, 19U));
        (void)st->deck.FeedAudioLevel(lvl, dt, kSdFreeBytes);
    }
}

void BuildMediaNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = sh.ActiveStateAs<MediaViewState>();
    if (!st)
    {
        return;
    }
    (st->tab == kTabLibrary)   ? BuildLibraryTabNodes(sh, b, body)
    : (st->tab == kTabPlaying) ? BuildPlayingTabNodes(*st, b, body)
    : (st->tab == kTabEq)      ? BuildEqTabNodes(*st, b, body)
                               : BuildVoiceTabNodes(*st, b, body);
    static constexpr std::array<std::string_view, 4U> kV{"Music library", "Now playing",
                                                         "Equaliser", "Voice recorder"};
    sh.ActiveDetailOpen() ? AddPopupOverlay(b, body, kV, sh.ActiveCursor(), 4, 160) : void();
}

void DrawE72CalcScreen(const void* raw, api::graphics::Rgb565Canvas& c, i32, i32, i32, i32) noexcept
{
    using R = api::graphics::e72::E72Renderer;
    using F = api::graphics::e72::E72FontFace;
    using TA = api::graphics::e72::E72TextAlign;
    using sv = std::string_view;
    const auto* st = static_cast<const seeds::CalcStateData*>(raw);
    if (!st)
    {
        return;
    }
    const auto blk = R::C565(0U), w = R::C565(0xFFFFU);
    R::FillRect(c, 4, 29, 255, 126, w);
    for (sz r = 0U; r < 4U; ++r)
    {
        const sv ex = st->tE[2U + (r >> 1U)].view();
        const sz sp = ex.rfind(' ');
        const bool eq = (r & 1U) != 0U;
        const sv op = eq ? "=" : (sp != sv::npos && sp ? ex.substr(sp - 1U, 1U) : "+");
        const sv vl = eq ? st->tR[2U + (r >> 1U)].view()
                         : (sp != sv::npos && sp + 1U < ex.size() ? ex.substr(sp + 1U) : ex);
        constexpr i32 kY[4]{34, 60, 80, 107};
        R::DrawTextVertCentered(c, 16, kY[r], 22, op, blk, F::Bold14, 20);
        R::DrawTextVertCentered(c, 248, kY[r], 22, vl, blk, F::Row17, 210, TA::End);
        !eq ? R::FillRect(c, 13, r ? 104 : 58, 238, 1, R::C565(0x7126U)) : void();
    }
    static constexpr sv kSym[10]{"+", "=", "-", "v", "x", "%", "/", "^", "+-", "v"};
    for (sz i = 0U, foc = st->foc == 17U ? 3U : st->foc % 10U; i < 10U; ++i)
    {
        const i32 bx = (i & 1U) ? 291 : 264, by = 37 + i32(i >> 1U) * 24;
        const bool dim = i == 5U || i == 9U;
        i == foc ? (R::FillRoundRect(c, bx - 4, by - 4, 26, 22, 2, R::C565(0xEF7DU)),
                    R::StrokeRoundRect(c, bx - 4, by - 4, 26, 22, 2, w))
                 : void();
        R::FillRoundGradV(c, bx, by, 18, 14, 1, R::C565(dim ? 0x8410U : 0xFFFFU),
                          R::C565(dim ? 0x528AU : 0xAD55U));
        R::StrokeRoundRect(c, bx, by, 18, 14, 1, R::C565(0x3186U));
        const auto ink = R::C565(dim ? 0x3186U : 0U);
        i == 3U
            ? (R::DrawLine(c, bx + 4, by + 8, bx + 7, by + 11, ink, 1),
               R::DrawLine(c, bx + 7, by + 11, bx + 10, by + 4, ink, 1),
               R::FillRect(c, bx + 10, by + 4, 5, 1, ink))
            : R::DrawTextVertCentered(c, bx + 9, by, 14, kSym[i], ink, F::Small13, 16, TA::Center);
    }
    R::FillRect(c, 4, 164, 312, 42, R::C565(0x6B4DU)), R::StrokeRoundRect(c, 4, 164, 312, 42, 0, w);
    R::FillRect(c, 26, 182, 11, 2, w), R::FillRect(c, 26, 187, 11, 2, w);
    constexpr u8 kM[10]{0x3FU, 0x06U, 0x5BU, 0x4FU, 0x66U, 0x6DU, 0x7DU, 0x07U, 0x7FU, 0x6FU};
    constexpr std::int8_t kS[7][4]{{2, 0, 9, 2},  {11, 2, 2, 8}, {11, 12, 2, 8}, {2, 20, 9, 2},
                                   {0, 12, 2, 8}, {0, 2, 2, 8},  {2, 10, 9, 2}};
    std::array<char, 28U> rb{};
    const sv res = st->err ? "ERR" : seeds::FmtFixSeed(st->res, rb, false);
    for (sz i = res.size(), dx = 307U; i > 0U; --i)
    {
        const char ch = res[i - 1U];
        dx -= ch == '.' ? 6U : 16U;
        (ch == '.' || ch == '-')
            ? R::FillRect(c, i32(dx) + (ch == '.' ? 1 : 2), ch == '.' ? 193 : 184,
                          ch == '.' ? 3 : 9, ch == '.' ? 3 : 2, w)
            : void();
        for (sz s = 0U, m = ch >= '0' && ch <= '9' ? kM[sz(ch - '0')] : 0U; s < 7U; ++s)
        {
            (m & (1U << s))
                ? R::FillRect(c, i32(dx) + kS[s][0], 174 + kS[s][1], kS[s][2], kS[s][3], w)
                : void();
        }
    }
}

} // namespace gbx::apps::desktop_shell::views
