/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project | Layer 4: DesktopShellMediaView.cpp
 */
#include "DesktopShellMediaState.hpp"

#include <algorithm>
#include <array>

#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"

namespace gbx::apps::desktop_shell::views
{
using namespace media_detail;
using K = ShellKey;
using i32 = std::int32_t;
using u8 = std::uint8_t;
using sz = std::size_t;

void InitMediaView(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    auto* st = sh.EmplaceActiveState<MediaViewState>();
    st->lastTickMs = nowMs;
    sh.SetActiveCursor(0U);
    if (sh.LiveContext())
        return InitLiveMediaDeck(sh, *st);
    for (const auto& tr : kSeedTracks)
        (void)st->deck.EnqueueTrack(tr.title, "/sd/music/track.flac", tr.durationMs);
    (void)st->deck.Play();
    (void)st->deck.SeekMs(102000U);
    PushMemoRecord(*st, "Memo_012.wav", 48000U);
    PushMemoRecord(*st, "Field_note.wav", 131000U);
    st->memoCursor = 1;
}

void HandleMediaInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = sh.ActiveStateAs<MediaViewState>();
    if (!st)
        return;
    st->error = {};
    if (st->confirmDelete)
    {
        if (ev.key == K::Up || ev.key == K::Down)
            return StepCursor(sh, ev.key, 2U);
        if (ev.key == K::Enter && sh.ActiveCursor() == 1U && st->media)
        {
            st->error = st->media->DeleteMemo(st->memoCursor);
            st->memoCursor = 0;
        }
        st->confirmDelete = false;
        return sh.SetActiveCursor(0U);
    }
    if (sh.ActiveDetailOpen())
    {
        if (ev.key == K::Up || ev.key == K::Down)
            return StepCursor(sh, ev.key, kTabCount);
        if (ev.key == K::Enter)
            st->tab = u8(sh.ActiveCursor() % kTabCount);
        sh.SetActiveDetailOpen(false);
        return sh.SetActiveCursor(0U);
    }
    if (ev.key == K::Menu)
    {
        sh.SetActiveDetailOpen(true);
        return sh.SetActiveCursor(st->tab);
    }
    if (ev.key == K::Tab)
    {
        st->tab = u8((st->tab + 1U) % kTabCount);
        return sh.SetActiveCursor(0U);
    }
    if (ev.key == K::Back && st->tab != kTabLibrary)
    {
        st->tab = kTabLibrary;
        return sh.SetActiveCursor(0U);
    }
    if (st->liveMode && !st->media && ev.key != K::Back)
    {
        st->error = foundation::StatusCode::DeviceOffline;
        return;
    }
    if (st->tab == kTabLibrary)
        HandleLibraryInput(sh, *st, ev);
    else if (st->tab == kTabPlaying)
        HandlePlayingInput(*st, ev);
    else if (st->tab == kTabEq)
        HandleEqInput(*st, ev);
    else
    {
        HandleVoiceInput(*st, ev);
        if (st->confirmDelete)
            sh.SetActiveCursor(0U);
    }
}

void TickMediaView(DesktopShell& sh, std::uint64_t nowMs) noexcept
{
    auto* st = sh.ActiveStateAs<MediaViewState>();
    if (!st)
        return;
    if (st->liveMode)
    {
        if (!st->media)
            return;
        const auto& deck = st->CurrentDeck();
        st->volumePct = deck.VolumePercent();
        st->vuLevel = st->media->VuMeter().LevelSegments(22U);
        st->recElapsedMs = deck.RecordedDurationMs();
        if (auto error = st->media->TakeError(); !error.is_ok())
            st->error = error;
        return;
    }
    const auto dt = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(nowMs > st->lastTickMs ? nowMs - st->lastTickMs : 0ULL, 200ULL));
    st->lastTickMs = nowMs;
    st->animTickMs += dt;
    st->deck.AdvanceMs(dt);
    if (st->deck.GetRecorderState() == RecorderState::Recording)
    {
        st->recElapsedMs += dt;
        const auto level = static_cast<std::uint16_t>(220U + ((st->animTickMs * 7U + 131U) % 680U));
        st->vuLevel = u8(std::clamp<std::uint32_t>(level / 48U, 4U, 19U));
        (void)st->deck.FeedAudioLevel(level, dt, kSdFreeBytes);
    }
}

void BuildMediaNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = sh.ActiveStateAs<MediaViewState>();
    if (!st)
        return;
    if (st->liveMode && !st->media)
        return BuildLibraryTabNodes(sh, b, body);
    if (st->tab == kTabLibrary)
        BuildLibraryTabNodes(sh, b, body);
    else if (st->tab == kTabPlaying)
        BuildPlayingTabNodes(*st, b, body);
    else if (st->tab == kTabEq)
        BuildEqTabNodes(*st, b, body);
    else
        BuildVoiceTabNodes(*st, b, body);
    constexpr std::array<std::string_view, 4> tabs{"Music library", "Now playing", "Equaliser",
                                                   "Voice recorder"};
    constexpr std::array<std::string_view, 2> confirm{"Cancel", "Delete memo"};
    if (st->confirmDelete)
        return AddPopupOverlay(b, body, confirm, sh.ActiveCursor(), 4, 160);
    if (sh.ActiveDetailOpen())
        return AddPopupOverlay(b, body, tabs, sh.ActiveCursor(), 4, 160);
    if (!st->error.is_ok())
    {
        using Code = foundation::StatusCode;
        const auto error = st->error.code();
        const auto node = b.AddAbsolute(body, UiNodeKind::Label, 10, 2, 300, 20);
        if (node != kInvalidNode)
            b.SetTexts(node, error == Code::NoSpaceLeft     ? "Insufficient SD space"
                             : error == Code::Busy          ? "Stop recording first"
                             : error == Code::DeviceOffline ? "Audio unavailable"
                             : error == Code::NotFound      ? "No audio selected"
                             : error == Code::OutOfRange    ? "End of list"
                                                            : "Audio or SD error");
    }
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
