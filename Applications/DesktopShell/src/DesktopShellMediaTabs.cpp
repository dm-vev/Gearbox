#include "DesktopShellMediaState.hpp"

#include <algorithm>
#include <array>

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

} // namespace

void BuildLibraryTabNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Library", "Playing", "EQ", "Voice"}, kTabLibrary);
    const std::size_t cur = std::min(shell.ActiveCursor(), kLibraryRows.size() - 1U);
    for (std::size_t i = 0U; i < kLibraryRows.size(); ++i)
    {
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 28, UiSizeMode::Fixed);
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
        b.SetTexts(row, kLibraryRows[i].label, kLibraryRows[i].count);
    }
}

void BuildPlayingTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Library", "Playing", "EQ", "Voice"}, kTabPlaying);
    const NodeId card = b.AddNode(body, UiNodeKind::MusicDeckCard, 0, UiSizeMode::Fill);
    if (card == kInvalidNode)
    {
        return;
    }
    const auto& tr = kSeedTracks[std::min(st.deck.CurrentTrackIndex(), kSeedTracks.size() - 1U)];
    const std::uint32_t durMs = std::max<std::uint32_t>(tr.durationMs, 1U);
    auto& cn = b.Tree().Node(card);
    cn.i0 = 0;
    cn.i1 = static_cast<std::int32_t>(
        std::min<std::uint64_t>((st.deck.PositionMs() * 100ULL) / durMs, 100ULL));
    b.SetTexts(card, tr.title, tr.artist, tr.albumMeta);
}

void BuildEqTabNodes(const MediaViewState& st, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Library", "Playing", "EQ", "Voice"}, kTabEq);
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
    AddTabStrip(b, body, {"Library", "Playing", "EQ", "Voice"}, kTabVoice);
    if (const NodeId card = b.AddNode(body, UiNodeKind::MusicDeckCard, 112, UiSizeMode::Fixed);
        card != kInvalidNode)
    {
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
        b.SetTexts(card, tw.view());
    }
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    if (paper == kInvalidNode)
    {
        return;
    }
    b.Tree().Node(paper).padX = 8;
    if (const NodeId hdr = b.AddNode(paper, UiNodeKind::Label, 14, UiSizeMode::Fixed);
        hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).font = E72FontFace::Bold14;
        b.Tree().Node(hdr).flags |= kFlagDarkBg;
        b.SetTexts(hdr, "Recordings");
    }
    if (const NodeId div = b.AddNode(paper, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed);
        div != kInvalidNode)
    {
        b.Tree().Node(div).wMode = UiSizeMode::Fill;
    }
    const std::size_t vis = std::min<std::size_t>(st.memoCount, 2U);
    for (std::size_t r = 0U; r < vis; ++r)
    {
        const std::size_t idx = (st.memoCount - vis) + r;
        const NodeId row = b.AddNode(paper, UiNodeKind::ListRow, 21, UiSizeMode::Fixed);
        if (row == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(row);
        rn.icon = E72IconId::Media;
        rn.iconSize = E72IconSize::S16;
        rn.font = E72FontFace::Grid14;
        rn.i0 = (r + 1U < vis) ? 1 : 0;
        rn.i1 = 1;
        rn.flags |= kFlagDarkBg;
        std::array<char, 16U> durBuf{};
        foundation::BufferWriter dw{durBuf};
        WriteMmSs(dw, st.memoDurationsMs[idx]);
        b.SetTexts(row, st.memoNames[idx].view(), dw.view());
    }
}

} // namespace gbx::apps::desktop_shell::views::media_detail
