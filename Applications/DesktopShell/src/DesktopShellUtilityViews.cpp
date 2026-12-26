#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/BookReader/BookReaderEngine.hpp"
#include "gbx/Applications/MediaPlayer/MediaDeckModel.hpp"
#include "gbx/Applications/OfflineMaps/MapTileViewer.hpp"
#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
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

constexpr std::array<std::uint8_t, 16U> kVaultDemoSalt{0x11U, 0x22U, 0x33U, 0x44U, 0x55U, 0x66U,
                                                       0x77U, 0x88U, 0x99U, 0xAAU, 0xBBU, 0xCCU,
                                                       0xDDU, 0xEEU, 0xFFU, 0x01U};

void BuildPimNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* p = shell.ActiveStateAs<pocket_pim::PimNotebookModel>();
    const std::uint8_t tab = shell.ActiveSubTab() % 4U;
    if (tab == 3U)
    {
        const NodeId grid = b.AddNode(body, UiNodeKind::CalendarGrid, 0, UiSizeMode::Fill);
        if (grid != kInvalidNode)
        {
            b.Tree().Node(grid).i0 = static_cast<std::int32_t>(shell.ActiveCursor() % 5U);
            foundation::StaticString<48U> evTitle{"Mesh Sync Check"};
            if (p != nullptr)
            {
                if (const auto ev = p->GetEventAt(0U); ev.has_value())
                {
                    (void)evTitle.assign(ev.value().title.view());
                }
            }
            b.SetTexts(grid, evTitle.view());
        }
        return;
    }
    if (tab == 1U)
    {
        foundation::StaticString<48U> title{"Field Plan"};
        foundation::StaticString<160U> noteBody{"Check LoRa antenna SWR"};
        if (p != nullptr)
        {
            if (const auto n = p->GetNoteAt(0U); n.has_value())
            {
                (void)title.assign(n.value().title.view());
                (void)noteBody.assign(n.value().body.view());
            }
        }
        AddDetailPaper(b, body, title.view(), shell.IsRussian() ? "Заметка" : "Note",
                       noteBody.view());
        return;
    }
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    for (std::size_t i = 0U; p != nullptr && i < 4U; ++i)
    {
        foundation::StaticString<48U> line{};
        foundation::StaticString<24U> meta{};
        if (tab == 0U)
        {
            if (const auto c = p->GetContactAt(i); c.has_value())
            {
                (void)line.assign(c.value().name.view());
                (void)meta.assign(c.value().phone.view());
            }
        }
        else if (const auto tk = p->GetTaskAt(i); tk.has_value())
        {
            (void)line.assign(tk.value().title.view());
            (void)meta.assign(tk.value().completed ? "DONE" : "TODO");
        }
        if (line.empty())
        {
            continue;
        }
        const NodeId r = b.AddNode(paper, UiNodeKind::ListRow, 36, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            auto& rn = b.Tree().Node(r);
            rn.icon = (tab == 0U) ? E72IconId::Contacts : E72IconId::Notes;
            rn.iconSize = E72IconSize::S32;
            rn.font = E72FontFace::Row17;
            rn.i0 = 1;
            rn.i1 = 1;
            rn.flags |= (i == shell.ActiveCursor()) ? kFlagSelected : kFlagDarkBg;
            b.SetTexts(r, line.view(), meta.view());
        }
    }
    if (tab == 0U)
    {
        const NodeId sb = b.AddNode(body, UiNodeKind::SearchBar, 30, UiSizeMode::Fixed);
        b.SetTexts(sb, "");
    }
}

void BuildBooksNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* bk = shell.ActiveStateAs<book_reader::BookReaderEngine>();
    if (bk == nullptr)
    {
        return;
    }
    std::array<char, 24U> pg{};
    foundation::BufferWriter w{pg};
    w.write("P").write_u64(bk->GetCurrentPageIndex() + 1U).write("/").write_u64(bk->GetPageCount());
    AddDetailPaper(b, body, bk->GetTitle(), w.view(), bk->GetPageText(bk->GetCurrentPageIndex()));
}

} // namespace

void InitUtilityView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::PocketPim)
    {
        auto* p = shell.EmplaceActiveState<pocket_pim::PimNotebookModel>();
        (void)p->AddContact("Alex Node", "@alex", "+1-555-0101");
        (void)p->AddContact("Elena Mesh", "@elena", "+1-555-0142");
        (void)p->AddNote("Field Plan", "Check LoRa antenna SWR", 1U);
        (void)p->AddTask("Verify OTA flash", 1U, 1U);
        (void)p->AddEvent(1U, 600U, 30U, "Mesh Sync Check");
    }
    else if (appId == ActiveAppId::BookReader)
    {
        auto* bk = shell.EmplaceActiveState<book_reader::BookReaderEngine>();
        (void)bk->LoadDocument("Gearbox6 Guide",
                               "# Overview\nPortable C++20 bare-metal OS for T-Deck Plus.\n"
                               "Static pools only. Zero heap fragmentation.\n"
                               "Use arrows to navigate and Tab for RU/EN.");
    }
    else if (appId == ActiveAppId::SecurityVault)
    {
        auto* v = shell.EmplaceActiveState<security_vault::TotpVaultModel>();
        const std::string_view pass{"gearbox"};
        (void)v->Initialize({reinterpret_cast<const std::uint8_t*>(pass.data()), pass.size()},
                            kVaultDemoSalt, 1U, 60000ULL, nowMs);
        std::array<std::uint8_t, 20U> sec{};
        const auto slen = security_vault::TotpVaultModel::DecodeBase32("JBSWY3DPEHPK3PXP", sec);
        if (slen.has_value())
        {
            const std::span<const std::uint8_t> sb{sec.data(), slen.value()};
            (void)v->AddEntry({"GitHub", "tikhon", "demo", sb, 30U, 6U}, nowMs);
            (void)v->AddEntry({"MeshNode", "ops", "demo", sb, 30U, 6U}, nowMs);
        }
    }
    else if (appId == ActiveAppId::OfflineMaps)
    {
        auto* m = shell.EmplaceActiveState<offline_maps::MapTileViewer>();
        m->SetCenter(557558000, 376173000);
        m->SetZoom(12U);
    }
    else if (appId == ActiveAppId::MediaPlayer)
    {
        auto* d = shell.EmplaceActiveState<media_player::MediaDeckModel>();
        (void)d->EnqueueTrack("01. Gearbox Boot Chime", "/sd/audio/boot.wav", 120000U);
        (void)d->EnqueueTrack("02. LoRa Night Drift", "/sd/audio/drift.wav", 180000U);
        (void)d->Play();
    }
}

void HandleUtilityInput(DesktopShell& shell, const ShellInputEvent& ev,
                        std::uint64_t nowMs) noexcept
{
    const ActiveAppId app = shell.CurrentApp();
    if (app == ActiveAppId::PocketPim && ev.key == ShellKey::Tab)
    {
        shell.SetActiveSubTab(static_cast<std::uint8_t>((shell.ActiveSubTab() + 1U) % 4U));
    }
    else if (app == ActiveAppId::BookReader)
    {
        auto* bk = shell.ActiveStateAs<book_reader::BookReaderEngine>();
        if (bk != nullptr && (ev.key == ShellKey::Right || ev.key == ShellKey::Down))
        {
            (void)bk->NextPage();
        }
        else if (bk != nullptr && (ev.key == ShellKey::Left || ev.key == ShellKey::Up))
        {
            (void)bk->PrevPage();
        }
    }
    else if (app == ActiveAppId::SecurityVault && ev.key == ShellKey::Enter)
    {
        auto* v = shell.ActiveStateAs<security_vault::TotpVaultModel>();
        if (v != nullptr && v->State() == security_vault::VaultState::Unlocked)
        {
            v->Lock();
        }
        else if (v != nullptr)
        {
            const std::string_view pass{"gearbox"};
            (void)v->Unlock({reinterpret_cast<const std::uint8_t*>(pass.data()), pass.size()},
                            nowMs);
        }
    }
    else if (app == ActiveAppId::OfflineMaps)
    {
        auto* m = shell.ActiveStateAs<offline_maps::MapTileViewer>();
        if (m == nullptr)
        {
            return;
        }
        if (ev.key == ShellKey::Enter)
        {
            (void)m->ZoomIn();
        }
        else if (ev.key == ShellKey::Tab)
        {
            (void)m->ZoomOut();
        }
        else if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
        {
            m->PanPixels(ev.key == ShellKey::Left ? -24 : 24, 0);
        }
        else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        {
            m->PanPixels(0, ev.key == ShellKey::Up ? -24 : 24);
        }
    }
    else if (app == ActiveAppId::MediaPlayer)
    {
        auto* d = shell.ActiveStateAs<media_player::MediaDeckModel>();
        if (d != nullptr && ev.key == ShellKey::Enter)
        {
            (d->GetPlaybackState() == media_player::PlaybackState::Playing) ? (void)d->Pause()
                                                                            : (void)d->Play();
        }
        else if (d != nullptr && ev.key == ShellKey::Right)
        {
            (void)d->NextTrack();
        }
    }
    else
    {
        StepCursor(shell, ev.key, 4U);
    }
}

void TickUtilityView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    if (shell.CurrentApp() == ActiveAppId::MediaPlayer)
    {
        if (auto* d = shell.ActiveStateAs<media_player::MediaDeckModel>(); d != nullptr)
        {
            d->AdvanceMs(16U);
        }
    }
    else if (shell.CurrentApp() == ActiveAppId::SecurityVault)
    {
        if (auto* v = shell.ActiveStateAs<security_vault::TotpVaultModel>(); v != nullptr)
        {
            (void)v->Tick(nowMs);
        }
    }
}

void BuildUtilityViewNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::PocketPim:
        BuildPimNodes(shell, b, body);
        break;
    case ActiveAppId::BookReader:
        BuildBooksNodes(shell, b, body);
        break;
    case ActiveAppId::SecurityVault:
        BuildVaultNodes(shell, b, body);
        break;
    case ActiveAppId::OfflineMaps:
        BuildMapsNodes(shell, b, body);
        break;
    case ActiveAppId::MediaPlayer:
        BuildMediaNodes(shell, b, body);
        break;
    default:
        break;
    }
}

} // namespace gbx::apps::desktop_shell::views
