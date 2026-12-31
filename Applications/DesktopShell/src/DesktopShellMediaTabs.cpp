/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMediaTabs.cpp
 *
 * Tab rendering routines for Media Player library, queue, and equaliser views.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include "DesktopShellMediaState.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"

namespace gbx::apps::desktop_shell::views::media_detail
{
namespace
{

void WriteMmSs(foundation::BufferWriter& w, std::uint32_t ms) noexcept
{
    const std::uint32_t sec = ms / 1000U;
    const std::uint32_t m = sec / 60U;
    const std::uint32_t s = sec % 60U;
    w.write(m < 10U ? "0" : "").write_u64(m).write(s < 10U ? ":0" : ":").write_u64(s);
}

std::string_view FormatAlbumCodec(std::string_view raw, std::span<char, 48U> out) noexcept
{
    foundation::BufferWriter w{out};
    const std::size_t dot = raw.find(" · ");
    if (dot != std::string_view::npos)
    {
        w.write(raw.substr(0U, dot)).write("|").write(raw.substr(dot + 3U)).write(" · Stereo");
    }
    else
    {
        w.write(raw).write("|FLAC · 44.1 kHz · Stereo");
    }
    return w.view();
}

} // namespace

void PushMemoRecord(MediaViewState& st, std::string_view label, std::uint32_t durMs) noexcept
{
    if (st.memoCount == kMaxMemos)
    {
        std::copy(st.memoNames.begin() + 1, st.memoNames.end(), st.memoNames.begin());
        std::copy(st.memoDurationsMs.begin() + 1, st.memoDurationsMs.end(),
                  st.memoDurationsMs.begin());
        --st.memoCount;
    }
    (void)st.memoNames[st.memoCount].assign(label);
    st.memoDurationsMs[st.memoCount++] = durMs;
}

void StartFreshRecording(DesktopShell& shell, MediaViewState& st) noexcept
{
    auto* ctx = shell.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->media != nullptr);
    if (st.deck.GetRecorderState() != RecorderState::Idle)
    {
        PushMemoRecord(st, st.deck.ActiveMemoLabel(), st.recElapsedMs);
        if (isLive)
        {
            (void)ctx->media->StopMemoRecording();
        }
        (void)st.deck.StopRecording();
    }
    std::array<char, 24U> buf{};
    foundation::BufferWriter lw{buf};
    const std::string_view stem = lw.write("Memo_0").write_u64(st.recSeq++).view();
    const std::size_t stemLen = stem.size();
    lw.write(".wav");
    st.recElapsedMs = 0U;
    (void)st.deck.StartRecording(lw.view(), kSdFreeBytes);
    if (isLive)
    {
        (void)ctx->media->StartMemoRecording({buf.data(), stemLen});
    }
}

bool InitLiveMediaDeck(DesktopShell& shell, MediaViewState& st) noexcept
{
    auto* ctx = shell.LiveContext();
    if (ctx == nullptr || ctx->media == nullptr)
    {
        return false;
    }
    (void)ctx->media->ScanMusicLibrary();
    (void)ctx->media->ScanRecordings();
    (void)ctx->media->ApplyVolumeMute(st.volumePct, st.deck.IsMuted());
    st.deck = ctx->media->Deck();
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        st.dbValues[i] = ctx->media->EqBandDb(i);
    }
    st.vuLevel = ctx->media->VuMeter().LevelSegments(19U);
    st.recElapsedMs = 0U;
    st.liveMode = true;
    return true;
}

void BuildLibraryTabNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    // Full 192px body height (no bogus tab bar), matching Astra 07_music.html library list.
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(list).padY = 4;
    const std::size_t cur = std::min(shell.ActiveCursor(), kLibraryRows.size() - 1U);
    const auto* ctx = shell.LiveContext();
    const bool isLive = (ctx != nullptr && ctx->media != nullptr);
    for (std::size_t i = 0U; i < kLibraryRows.size(); ++i)
    {
        const NodeId row = b.AddNode(list, UiNodeKind::ListRow, 30, UiSizeMode::Fixed);
        if (row == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(row);
        rn.icon = kLibraryRows[i].icon;
        rn.iconSize = E72IconSize::S24;
        rn.font = E72FontFace::Row17;
        rn.i0 = 0;
        rn.i1 = 1;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        std::string_view cnt = kLibraryRows[i].count;
        std::array<char, 12U> cb{};
        if (isLive && i == 3U)
        {
            cnt = foundation::BufferWriter{cb}.write_u64(ctx->media->Deck().TrackCount()).view();
        }
        else if (isLive && i == 5U)
        {
            cnt = foundation::BufferWriter{cb}.write_u64(ctx->media->RecordingCount()).view();
        }
        else if (isLive)
        {
            cnt = "SD";
        }
        b.SetTexts(row, kLibraryRows[i].label, cnt);
    }
    const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 28, 6, 180);
    if (sb != kInvalidNode)
    {
        auto& sn = b.Tree().Node(sb);
        sn.i0 = 6;
        sn.i1 = 6;
        sn.i2 = 0;
    }
}

void BuildPlayingTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const NodeId card = b.AddNode(body, UiNodeKind::MusicDeckCard, 0, UiSizeMode::Fill);
    if (card == kInvalidNode)
    {
        return;
    }
    const auto liveTr = st.deck.CurrentTrack();
    if (st.liveMode && !liveTr.has_value())
    {
        auto& cn = b.Tree().Node(card);
        cn.i0 = 0;
        cn.i1 = 0;
        cn.i2 = static_cast<std::int32_t>(std::min<std::uint32_t>(st.volumePct, 100U));
        b.SetTexts(card, "No tracks on /sd/music", "Insert microSD", "No audio|SD:/music");
        return;
    }
    const bool useSeed = !st.liveMode && liveTr.has_value() &&
                         liveTr->path.view() == "/sd/music/track.flac" &&
                         st.deck.CurrentTrackIndex() < kSeedTracks.size();
    const auto& tr = kSeedTracks[std::min(st.deck.CurrentTrackIndex(), kSeedTracks.size() - 1U)];
    const std::string_view title = liveTr.has_value() ? liveTr->title.view() : tr.title;
    const std::string_view artist =
        useSeed ? tr.artist : (liveTr.has_value() ? "/sd/music" : tr.artist);
    const std::string_view metaRaw =
        useSeed ? tr.albumMeta : (liveTr.has_value() ? liveTr->path.view() : tr.albumMeta);
    const std::uint32_t durMs =
        std::max<std::uint32_t>(liveTr.has_value() ? liveTr->durationMs : tr.durationMs, 1U);
    const std::uint32_t posSec =
        std::min<std::uint32_t>(static_cast<std::uint32_t>(st.deck.PositionMs() / 1000ULL), 1023U);
    const std::uint32_t durSec = std::min<std::uint32_t>(durMs / 1000U, 1023U);
    const std::uint32_t vol = std::min<std::uint32_t>(st.volumePct, 100U);
    auto& cn = b.Tree().Node(card);
    cn.i0 = 0;
    cn.i1 = static_cast<std::int32_t>(
        std::min<std::uint64_t>((st.deck.PositionMs() * 100ULL) / durMs, 100ULL));
    cn.i2 = static_cast<std::int32_t>((durSec << 17U) | (posSec << 7U) | vol);
    if (st.deck.GetPlaybackState() == PlaybackState::Playing)
    {
        cn.flags |= kFlagActive;
    }
    std::array<char, 48U> metaBuf{};
    b.SetTexts(card, title, artist, FormatAlbumCodec(metaRaw, metaBuf));
}

void BuildEqTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const NodeId eqNode = b.AddNode(body, UiNodeKind::EqMeter, 0, UiSizeMode::Fill);
    if (eqNode == kInvalidNode)
    {
        return;
    }
    auto& sc = SharedScratch();
    sc.eq = {};
    sc.eq.preset = kPresetLabels[st.eqPreset];
    sc.eq.dbValues = st.dbValues;
    sc.eq.labels = kEqFreqLabels;
    sc.eq.focusBand = st.focusBand;
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        sc.eq.bands[i] = static_cast<std::uint8_t>(
            std::clamp<std::int32_t>((static_cast<std::int32_t>(st.dbValues[i]) + 12) / 3, 1, 8));
    }
    b.Tree().Node(eqNode).userData = &sc.eq;
}

void BuildVoiceTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const NodeId card = b.AddNode(body, UiNodeKind::MusicDeckCard, 0, UiSizeMode::Fill);
    if (card == kInvalidNode)
    {
        return;
    }
    auto& cn = b.Tree().Node(card);
    cn.i0 = 1;
    cn.i1 = static_cast<std::int32_t>(st.vuLevel);
    cn.i2 = static_cast<std::int32_t>(st.recBtnFocus);
    if (st.deck.GetRecorderState() == RecorderState::Recording)
    {
        cn.flags |= kFlagActive;
    }
    std::array<char, 16U> tBuf{};
    foundation::BufferWriter tw{tBuf};
    WriteMmSs(tw, st.recElapsedMs);
    std::array<char, 40U> m0{}, m1{};
    std::string_view r0{}, r1{};
    const std::size_t vis = std::min<std::size_t>(st.memoCount, 2U);
    for (std::size_t r = 0U; r < vis; ++r)
    {
        const std::size_t idx = (st.memoCount - vis) + r;
        foundation::BufferWriter mw{(r == 0U) ? m0 : m1};
        mw.write(st.memoNames[idx].view()).write("|");
        WriteMmSs(mw, st.memoDurationsMs[idx]);
        if (r == 0U)
        {
            r0 = mw.view();
        }
        else
        {
            r1 = mw.view();
        }
    }
    b.SetTexts(card, tw.view(), r0, r1);
}

} // namespace gbx::apps::desktop_shell::views::media_detail
