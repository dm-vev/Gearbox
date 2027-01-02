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

std::string_view LiveMetadata(const media_player::MediaLibraryFile& file,
                              std::span<char> out) noexcept
{
    foundation::BufferWriter w{out};
    const auto path = file.path.view();
    const auto ext = path.substr(path.rfind('.') + 1);
    const auto codec = foundation::AsciiText::EqualsIgnoreCase(ext, "mp3")   ? "MP3"
                       : foundation::AsciiText::EqualsIgnoreCase(ext, "wav") ? "WAV"
                                                                             : "FLAC";
    w.write(file.album.empty() ? "Unknown album" : file.album.view()).write("|").write(codec);
    if (file.rateHz)
        w.write(" · ").write_u64(file.rateHz).write(" Hz");
    if (file.channels)
        w.write(file.channels == 1 ? " · Mono" : " · Stereo");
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

void BuildPlayingTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const NodeId card = b.AddNode(body, UiNodeKind::MusicDeckCard, 0, UiSizeMode::Fill);
    if (card == kInvalidNode)
    {
        return;
    }
    auto& cn = b.Tree().Node(card);
    const auto& deck = st.CurrentDeck();
    const auto track = deck.CurrentTrack();
    cn.i2 = st.volumePct;
    if (!track)
        return b.SetTexts(card, st.libraryStatus.is_ok() ? "No tracks in /sd/music"
                                                         : "Cannot read /sd/music");
    const auto duration = track->durationMs;
    const auto position = std::min(deck.PositionMs(), duration);
    const auto pct = duration ? position * 100ULL / duration : 0ULL;
    // Seven low bits hold percent. Each seconds field fits the full uint32_t ms range.
    cn.i1 = static_cast<std::int32_t>(((position / 1000U) << 7U) | pct);
    cn.i2 = static_cast<std::int32_t>(((duration / 1000U) << 7U) | st.volumePct);
    if (deck.GetPlaybackState() == PlaybackState::Playing)
        cn.flags |= kFlagActive;
    const auto index = deck.CurrentTrackIndex();
    std::array<char, 96U> buf{};
    if (st.media)
    {
        const auto* file = st.media->SongAt(index);
        if (!file)
            return;
        return b.SetTexts(card, file->title.view(),
                          file->artist.empty() ? "Unknown artist" : file->artist.view(),
                          LiveMetadata(*file, buf));
    }
    const auto& seed = kSeedTracks[index % kSeedTracks.size()];
    const auto raw = seed.albumMeta;
    const auto sep = raw.find(" · ");
    foundation::BufferWriter meta{buf};
    meta.write(raw.substr(0, sep)).write("|").write(raw.substr(sep + 4)).write(" · Stereo");
    b.SetTexts(card, seed.title, seed.artist, meta.view());
}

void BuildEqTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept
{
    if (st.editEq)
    {
        const NodeId eqNode = b.AddNode(body, UiNodeKind::EqMeter, 0, UiSizeMode::Fill);
        if (eqNode != kInvalidNode)
        {
            auto& sc = SharedScratch();
            sc.eq = {};
            sc.eq.preset =
                st.eqPreset < kPresetLabels.size() ? kPresetLabels[st.eqPreset] : "Custom";
            sc.eq.dbValues = st.dbValues, sc.eq.labels = kEqFreqLabels;
            sc.eq.focusBand = st.focusBand;
            for (std::size_t i = 0U; i < 5U; ++i)
            {
                sc.eq.bands[i] = static_cast<std::uint8_t>(std::clamp<std::int32_t>(
                    (static_cast<std::int32_t>(st.dbValues[i]) + 12) / 3, 1, 8));
            }
            b.Tree().Node(eqNode).userData = &sc.eq;
        }
        return;
    }
    if (const NodeId card = b.AddNode(body, UiNodeKind::MusicDeckCard, 0, UiSizeMode::Fill);
        card != kInvalidNode)
    {
        auto& cn = b.Tree().Node(card);
        cn.i0 = 2, cn.i1 = static_cast<std::int32_t>(st.focusBand % 6U), cn.i2 = st.eqPreset;
    }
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
    if (st.CurrentDeck().GetRecorderState() == RecorderState::Recording)
    {
        cn.flags |= kFlagActive;
    }
    std::array<char, 16U> tBuf{};
    foundation::BufferWriter tw{tBuf};
    WriteMmSs(tw, st.recElapsedMs);
    std::array<char, 72U> m0{}, m1{};
    std::string_view r0{}, r1{};
    const auto count = st.MemoCount();
    if (st.media)
    {
        cn.i2 |= 4;
        if (st.media->MemoPlaying())
            cn.i2 |= 8;
        if (!count)
            r0 = st.memoStatus.is_ok() ? "No saved memos" : "Cannot read recordings";
    }
    const auto first = st.FirstMemo();
    for (std::size_t r = 0; r < 2 && first + r < count; ++r)
    {
        const auto idx = first + r;
        foundation::BufferWriter mw{r == 0 ? m0 : m1};
        if (st.media)
        {
            const auto* file = st.media->RecordingAt(idx);
            if (!file)
                continue;
            mw.write(idx == st.memoCursor ? "> " : "  ").write(file->title.view()).write("|");
            WriteMmSs(mw, file->durationMs);
        }
        else
        {
            mw.write(st.memoNames[idx].view()).write("|");
            WriteMmSs(mw, st.memoDurationsMs[idx]);
        }
        (r == 0 ? r0 : r1) = mw.view();
    }
    b.SetTexts(card, tw.view(), r0, r1);
}

} // namespace gbx::apps::desktop_shell::views::media_detail

namespace gbx::apps::desktop_shell::views
{
void BuildEmulatorHubRows(const DesktopShell& sh, UiBuilder& b, NodeId body,
                          std::span<const std::string_view> labels, bool hasLiveRoms) noexcept
{
    using namespace api::graphics::e72;
    using namespace api::user_interface::tree;
    auto& tr = b.Tree();
    const std::size_t rc = labels.size(), cur = rc ? std::min(sh.ActiveCursor(), rc - 1U) : 0U;
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    tr.Node(list).padX = 3;
    for (std::size_t i = 0U; i < rc; ++i)
    {
        auto& nd = tr.Node(b.AddNode(list, UiNodeKind::ListRow, 32, UiSizeMode::Fixed));
        nd.wMode = UiSizeMode::Fixed, nd.fixedW = 305, nd.i0 = 0, nd.i1 = 1;
        nd.icon = E72IconId::Games, nd.iconSize = E72IconSize::S24, nd.font = E72FontFace::Row17;
        nd.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        b.SetTexts(NodeId(&nd - &tr.Node(0U)), labels[i],
                   i < 2U ? "Built-in" : (hasLiveRoms ? "SD:/roms" : "SD"));
    }
    AddAppScrollbar(b, body, 25, 190, rc, rc, 0U);
}
} // namespace gbx::apps::desktop_shell::views
