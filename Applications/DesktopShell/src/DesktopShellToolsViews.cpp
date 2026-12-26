#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/MediaPlayer/MediaDeckModel.hpp"
#include "gbx/Applications/OfflineMaps/MapTileViewer.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultModel.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using api::graphics::e72::E72FontFace;
using api::graphics::e72::E72IconId;
using api::graphics::e72::E72IconSize;
using api::user_interface::tree::kFlagDarkBg;
using api::user_interface::tree::kFlagSelected;
using api::user_interface::tree::kInvalidNode;

std::array<foundation::StaticString<16U>, 4U> g_totpCodes{};

} // namespace

void BuildVaultNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    auto* v = const_cast<security_vault::TotpVaultModel*>(
        shell.ActiveStateAs<security_vault::TotpVaultModel>());
    const NodeId paper = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(paper).padX = 4;
    b.Tree().Node(paper).padY = 4;
    b.Tree().Node(paper).gap = 2;
    if (v == nullptr)
    {
        return;
    }
    const std::uint64_t sec = shell.LastNowMs() / 1000ULL;
    for (std::size_t i = 0U; i < v->VisibleEntryCount() && i < 3U; ++i)
    {
        security_vault::CredentialRecord rec{};
        if (!v->ReadEntry(i, rec, shell.LastNowMs()).is_ok())
        {
            continue;
        }
        const auto c = v->ComputeEntryTotp(i, sec, shell.LastNowMs());
        std::array<char, 16U> cb{};
        foundation::BufferWriter cw{cb};
        c.has_value() ? cw.write_u64(c.value()) : cw.write("LOCKED");
        (void)g_totpCodes[i].assign(cw.view());
        const NodeId row = b.AddNode(paper, UiNodeKind::SettingRow, 46, UiSizeMode::Fixed);
        if (row != kInvalidNode)
        {
            if (i == shell.ActiveCursor())
            {
                b.Tree().Node(row).flags |= kFlagSelected;
            }
            b.Tree().Node(row).flags |= kFlagDarkBg;
            b.SetTexts(row, rec.label.view(), g_totpCodes[i].view());
        }
        rec.Clear();
    }
    const NodeId pb = b.AddNode(body, UiNodeKind::ProgressBar, 12, UiSizeMode::Fixed);
    if (pb != kInvalidNode)
    {
        b.Tree().Node(pb).i0 = static_cast<std::int32_t>(30U - (sec % 30U));
        b.Tree().Node(pb).i1 = 30;
    }
}

void BuildMapsNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* m = shell.ActiveStateAs<offline_maps::MapTileViewer>();
    const NodeId vp = b.AddNode(body, UiNodeKind::MapViewport, 0, UiSizeMode::Fill);
    if (vp == kInvalidNode)
    {
        return;
    }
    auto& vn = b.Tree().Node(vp);
    if (m != nullptr)
    {
        const std::int32_t lat = m->GetCenterLatE7();
        const std::int32_t lon = m->GetCenterLonE7();
        std::array<char, 48U> coords{};
        foundation::BufferWriter cw{coords};
        cw.write("Z")
            .write_u64(m->GetZoom())
            .write(" · ")
            .write_i64(lat / 10000000)
            .write(".")
            .write_i64(std::abs((lat / 100000) % 100))
            .write("N ")
            .write_i64(lon / 10000000)
            .write(".")
            .write_i64(std::abs((lon / 100000) % 100))
            .write("E");
        vn.i0 = static_cast<std::int32_t>((lon - 376173000) / 1500);
        vn.i1 = static_cast<std::int32_t>((557558000 - lat) / 1500);
        vn.i2 = static_cast<std::int32_t>(m->GetZoom());
        b.SetTexts(vp, shell.IsRussian() ? "Ови Карты · Москва" : "Ovi Maps · Central", cw.view(),
                   "2 km");
    }
    else
    {
        vn.i2 = 12;
        b.SetTexts(vp, "Ovi Maps", "Z12 · 55.75N 37.62E", "2 km");
    }
}

void BuildMediaNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* d = shell.ActiveStateAs<media_player::MediaDeckModel>();
    const NodeId card = b.AddNode(body, UiNodeKind::MusicDeckCard, 56, UiSizeMode::Fixed);
    const NodeId pb = b.AddNode(body, UiNodeKind::ProgressBar, 10, UiSizeMode::Fixed);
    if (d != nullptr && d->CurrentTrack().has_value())
    {
        const auto tr = d->CurrentTrack().value();
        const bool playing = (d->GetPlaybackState() == media_player::PlaybackState::Playing);
        b.SetTexts(card, tr.title.view(), playing ? "PLAYING · MP3/WAV" : "PAUSED · MP3/WAV");
        if (pb != kInvalidNode)
        {
            b.Tree().Node(pb).i0 = static_cast<std::int32_t>(d->PositionMs() / 1000U);
            b.Tree().Node(pb).i1 =
                static_cast<std::int32_t>(std::max<std::uint32_t>(tr.durationMs / 1000U, 1U));
        }
    }
    else
    {
        b.SetTexts(card, "Music Deck", "No track");
    }
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    static constexpr std::array<std::string_view, 2U> kTracks{"01. Gearbox Boot Chime",
                                                              "02. LoRa Night Drift"};
    for (std::size_t i = 0U; i < kTracks.size(); ++i)
    {
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            auto& rn = b.Tree().Node(r);
            rn.icon = E72IconId::Music;
            rn.iconSize = E72IconSize::S16;
            rn.font = E72FontFace::Title16;
            rn.i0 = 1;
            rn.i1 = 1;
            if (i == shell.ActiveCursor() % kTracks.size())
            {
                rn.flags |= kFlagSelected;
            }
            b.SetTexts(r, kTracks[i], i == 0U ? "02:00" : "03:00");
        }
    }
}

} // namespace gbx::apps::desktop_shell::views
