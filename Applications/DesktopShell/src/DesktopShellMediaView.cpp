/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMediaView.cpp
 * Media player and voice recorder state machine, EQ presets, and Back handling.
 */
#include "DesktopShellMediaState.hpp"

#include <algorithm>
#include <array>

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

void SyncDeck(DesktopShell& shell, MediaViewState& st) noexcept
{
    if (auto* c = shell.LiveContext(); c != nullptr && c->media != nullptr)
    {
        st.deck = c->media->Deck();
    }
}

void HandleLibraryInput(DesktopShell& shell, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    auto* ctx = shell.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->media != nullptr);
    const std::size_t tracks = isLive ? ctx->media->Deck().TrackCount() : 0U;
    const std::size_t rowCount = isLive ? (tracks + 1U) : kLibraryRows.size();
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        return StepCursor(shell, ev.key, rowCount);
    }
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        st.tab = static_cast<std::uint8_t>(
            (st.tab + ((ev.key == ShellKey::Right) ? 1U : (kTabCount - 1U))) % kTabCount);
        return shell.SetActiveCursor(0U);
    }
    if (ev.key == ShellKey::Enter)
    {
        const std::size_t cur = std::min(shell.ActiveCursor(), rowCount - 1U);
        if (isLive)
        {
            if (cur >= tracks)
            {
                return static_cast<void>(st.tab = kTabVoice);
            }
            for (std::size_t g = 0U; g < tracks && ctx->media->Deck().CurrentTrackIndex() != cur;
                 ++g)
            {
                (void)ctx->media->Deck().NextTrack();
            }
            return (void)ctx->media->PlayCurrent(), SyncDeck(shell, st),
                   static_cast<void>(st.tab = kTabPlaying);
        }
        st.tab = (cur == 5U) ? kTabVoice : kTabPlaying;
        if (st.tab == kTabPlaying && st.deck.GetPlaybackState() != PlaybackState::Playing)
        {
            (void)st.deck.Play();
        }
    }
}

void HandlePlayingInput(DesktopShell& shell, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    auto* ctx = shell.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->media != nullptr);
    if (ev.key == ShellKey::Enter)
    {
        const bool pause = (st.deck.GetPlaybackState() == PlaybackState::Playing);
        isLive ? ((void)(pause ? ctx->media->PauseCurrent() : ctx->media->PlayCurrent()),
                  SyncDeck(shell, st))
               : (void)(pause ? st.deck.Pause() : st.deck.Play());
    }
    else if (ev.key == ShellKey::Right || ev.key == ShellKey::Left)
    {
        const bool fwd = (ev.key == ShellKey::Right);
        isLive
            ? ((void)(fwd ? ctx->media->NextTrack() : ctx->media->PrevTrack()), SyncDeck(shell, st))
            : (void)(fwd ? st.deck.NextTrack() : st.deck.PreviousTrack());
    }
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::int32_t v =
            static_cast<std::int32_t>(st.volumePct) + (ev.key == ShellKey::Up ? 5 : -5);
        st.volumePct = static_cast<std::uint8_t>(std::clamp<std::int32_t>(v, 0, 100));
        st.deck.SetVolume(st.volumePct);
        isLive ? (void)ctx->media->ApplyVolumeMute(st.volumePct, st.deck.IsMuted()) : void();
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == '[' || ev.ascii == ']'))
    {
        const std::uint32_t pos = st.deck.PositionMs();
        const std::uint32_t tgt =
            (ev.ascii == ']') ? (pos + 10000U) : ((pos > 10000U) ? (pos - 10000U) : 0U);
        if (isLive)
        {
            (void)ctx->media->Deck().SeekMs(tgt);
            (ctx->media->Deck().GetPlaybackState() == PlaybackState::Playing)
                ? (void)ctx->media->PlayCurrent()
                : void();
            SyncDeck(shell, st);
        }
        else
        {
            (void)st.deck.SeekMs(tgt);
        }
    }
}

void HandleEqInput(DesktopShell& shell, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    auto* ctx = shell.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->media != nullptr);
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        st.focusBand =
            static_cast<std::uint8_t>((st.focusBand + (ev.key == ShellKey::Right ? 1U : 4U)) % 5U);
    }
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::int32_t n = static_cast<std::int32_t>(st.dbValues[st.focusBand]) +
                               (ev.key == ShellKey::Up ? 1 : -1);
        st.dbValues[st.focusBand] = static_cast<std::int8_t>(std::clamp<std::int32_t>(n, -12, 12));
        if (isLive)
        {
            (void)ctx->media->SetEqBand(st.focusBand, st.dbValues[st.focusBand]);
        }
    }
    else if (ev.key == ShellKey::Enter ||
             (ev.key == ShellKey::Char && (ev.ascii == 'p' || ev.ascii == 'P')))
    {
        st.eqPreset = static_cast<std::uint8_t>((st.eqPreset + 1U) % kPresetLabels.size());
        st.dbValues = kPresetCurves[st.eqPreset];
        if (isLive)
        {
            for (std::size_t i = 0U; i < 5U; ++i)
            {
                (void)ctx->media->SetEqBand(i, st.dbValues[i]);
            }
        }
    }
}

void HandleVoiceInput(DesktopShell& shell, MediaViewState& st, const ShellInputEvent& ev) noexcept
{
    auto* ctx = shell.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->media != nullptr);
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        st.recBtnFocus = static_cast<std::uint8_t>(
            (st.recBtnFocus + (ev.key == ShellKey::Right ? 1U : 2U)) % 3U);
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'r' || ev.ascii == 'R'))
    {
        StartFreshRecording(shell, st);
    }
    else if (ev.key == ShellKey::Enter)
    {
        const RecorderState rs = st.deck.GetRecorderState();
        if (st.recBtnFocus == 0U)
        {
            if (rs == RecorderState::Paused)
            {
                (void)st.deck.ResumeRecording(kSdFreeBytes);
            }
            else
            {
                StartFreshRecording(shell, st);
            }
        }
        else if (st.recBtnFocus == 1U && rs != RecorderState::Idle)
        {
            PushMemoRecord(st, st.deck.ActiveMemoLabel(), st.recElapsedMs);
            if (isLive)
            {
                (void)ctx->media->StopMemoRecording();
            }
            (void)st.deck.StopRecording();
        }
        else if (st.recBtnFocus == 2U)
        {
            st.tab = kTabPlaying;
            (void)st.deck.Play();
            if (isLive)
            {
                (void)ctx->media->PlayCurrent();
            }
        }
    }
}

} // namespace

void InitMediaView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* st = shell.EmplaceActiveState<MediaViewState>();
    st->lastTickMs = nowMs;
    if (InitLiveMediaDeck(shell, *st))
    {
        shell.SetActiveCursor(0U);
        return;
    }
    for (const auto& tr : kSeedTracks)
    {
        (void)st->deck.EnqueueTrack(tr.title, "/sd/music/track.flac", tr.durationMs);
    }
    st->deck.SetVolume(st->volumePct);
    (void)st->deck.Play();
    (void)st->deck.SeekMs(102000U);
    PushMemoRecord(*st, "Memo_012.wav", 48000U);
    PushMemoRecord(*st, "Field_note.wav", 131000U);
    shell.SetActiveCursor(0U);
}

void HandleMediaInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = shell.ActiveStateAs<MediaViewState>();
    if (st == nullptr)
    {
        return;
    }
    if (shell.ActiveDetailOpen())
    {
        if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        {
            StepCursor(shell, ev.key, kTabCount);
        }
        else if (ev.key == ShellKey::Enter)
        {
            st->tab = static_cast<std::uint8_t>(shell.ActiveCursor() % kTabCount);
            shell.SetActiveDetailOpen(false);
            shell.SetActiveCursor(0U);
        }
        else if (ev.key == ShellKey::Menu || ev.key == ShellKey::Back)
        {
            shell.SetActiveDetailOpen(false);
        }
        return;
    }
    if (ev.key == ShellKey::Back)
    {
        shell.ReturnHome();
        return;
    }
    if (ev.key == ShellKey::Menu)
    {
        shell.SetActiveDetailOpen(true);
        shell.SetActiveCursor(st->tab);
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % kTabCount);
        shell.SetActiveCursor(0U);
        return;
    }
    if (st->tab == kTabLibrary)
    {
        HandleLibraryInput(shell, *st, ev);
    }
    else if (st->tab == kTabPlaying)
    {
        HandlePlayingInput(shell, *st, ev);
    }
    else if (st->tab == kTabEq)
    {
        HandleEqInput(shell, *st, ev);
    }
    else
    {
        HandleVoiceInput(shell, *st, ev);
    }
}

void TickMediaView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* st = shell.ActiveStateAs<MediaViewState>();
    if (st == nullptr)
    {
        return;
    }
    const std::uint64_t raw = (nowMs > st->lastTickMs) ? (nowMs - st->lastTickMs) : 16ULL;
    st->lastTickMs = nowMs;
    const auto dt = static_cast<std::uint32_t>(std::min<std::uint64_t>(raw, 200ULL));
    st->animTickMs += dt;
    auto* ctx = shell.LiveContext();
    if (ctx != nullptr && ctx->media != nullptr)
    {
        ctx->media->Deck().AdvanceMs(dt);
        st->deck = ctx->media->Deck();
        st->vuLevel = ctx->media->VuMeter().LevelSegments(19U);
        if (st->deck.GetRecorderState() == RecorderState::Recording)
        {
            st->recElapsedMs += dt;
        }
        return;
    }
    st->deck.AdvanceMs(dt);
    if (st->deck.GetRecorderState() == RecorderState::Recording)
    {
        st->recElapsedMs += dt;
        const auto lvl = static_cast<std::uint16_t>(220U + ((st->animTickMs * 7U + 131U) % 680U));
        st->vuLevel = static_cast<std::uint8_t>(std::clamp<std::uint32_t>(lvl / 48U, 4U, 19U));
        (void)st->deck.FeedAudioLevel(lvl, dt, kSdFreeBytes);
    }
}

void BuildMediaNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<MediaViewState>();
    if (st == nullptr)
    {
        return;
    }
    (st->tab == kTabLibrary)   ? BuildLibraryTabNodes(shell, b, body)
    : (st->tab == kTabPlaying) ? BuildPlayingTabNodes(*st, b, body)
    : (st->tab == kTabEq)      ? BuildEqTabNodes(*st, b, body)
                               : BuildVoiceTabNodes(*st, b, body);
    if (shell.ActiveDetailOpen())
    {
        static constexpr std::array<std::string_view, 4U> kViews{"Music library", "Now playing",
                                                                 "Equaliser", "Voice recorder"};
        AddPopupOverlay(b, body, kViews, shell.ActiveCursor(), 4, 160);
    }
}

} // namespace gbx::apps::desktop_shell::views
