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

using api::graphics::Rgb565Canvas;
using api::user_interface::ThemePalette;

constexpr std::array<std::uint8_t, 16U> kVaultDemoSalt{0x11U, 0x22U, 0x33U, 0x44U, 0x55U, 0x66U,
                                                       0x77U, 0x88U, 0x99U, 0xAAU, 0xBBU, 0xCCU,
                                                       0xDDU, 0xEEU, 0xFFU, 0x01U};

void RenderPim(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* p = shell.ActiveStateAs<pocket_pim::PimNotebookModel>();
    const ThemePalette& t = shell.Theme();
    const std::uint8_t tab = shell.ActiveSubTab() % 4U;
    static constexpr std::array<std::string_view, 4U> kTabs{"Contacts", "Notes", "Tasks", "Events"};
    DrawClippedText(canvas, {8, 48, 220U, 12U}, kTabs[tab], t.m_accentLink);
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
        else if (tab == 1U)
        {
            if (const auto n = p->GetNoteAt(i); n.has_value())
            {
                (void)line.assign(n.value().title.view());
                (void)meta.assign("NOTE");
            }
        }
        else if (tab == 2U)
        {
            if (const auto tk = p->GetTaskAt(i); tk.has_value())
            {
                (void)line.assign(tk.value().title.view());
                (void)meta.assign(tk.value().completed ? "DONE" : "TODO");
            }
        }
        else if (const auto ev = p->GetEventAt(i); ev.has_value())
        {
            (void)line.assign(ev.value().title.view());
            (void)meta.assign("EVENT");
        }
        if (!line.empty())
        {
            DrawFocusRow(canvas, MakeRect(6, 66 + static_cast<std::int32_t>(i) * 28, 308, 24),
                         line.view(), meta.view(), i == shell.ActiveCursor(), t);
        }
    }
    DrawSoftKeys(canvas, "Back:Home", "Tab:Section", "PIM", t);
}

void RenderBooks(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* b = shell.ActiveStateAs<book_reader::BookReaderEngine>();
    const ThemePalette& t = shell.Theme();
    if (b != nullptr)
    {
        DrawClippedText(canvas, {8, 48, 220U, 12U}, b->GetTitle(), t.m_accentLink);
        std::array<char, 24U> pg{};
        foundation::BufferWriter w{pg};
        w.write("P")
            .write_u64(b->GetCurrentPageIndex() + 1U)
            .write("/")
            .write_u64(b->GetPageCount());
        DrawClippedText(canvas, {250, 48, 62U, 12U}, w.view(), t.m_pendingAmber);
        const std::string_view txt = b->GetPageText(b->GetCurrentPageIndex());
        std::int32_t y = 66;
        for (std::size_t pos = 0U; pos < txt.size() && y < 204; pos += 48U, y += 11)
        {
            DrawClippedText(canvas, MakeRect(8, y, 304, 11), txt.substr(pos, 48U), t.m_textPrimary);
        }
    }
    DrawSoftKeys(canvas, "Back:Home", "L/R:Page", "UTF-8", t);
}

void RenderVault(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    auto* v = const_cast<security_vault::TotpVaultModel*>(
        shell.ActiveStateAs<security_vault::TotpVaultModel>());
    const ThemePalette& t = shell.Theme();
    if (v != nullptr)
    {
        const std::uint64_t sec = shell.LastNowMs() / 1000ULL;
        for (std::size_t i = 0U; i < v->VisibleEntryCount() && i < 4U; ++i)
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
            DrawFocusRow(canvas, MakeRect(6, 52 + static_cast<std::int32_t>(i) * 32, 308, 26),
                         rec.label.view(), cw.view(), i == shell.ActiveCursor(), t);
            rec.Clear();
        }
        if (v->State() == security_vault::VaultState::Locked)
        {
            DrawClippedText(canvas, {16, 110, 288U, 14U}, "VAULT LOCKED - Enter to unlock",
                            t.m_pendingAmber);
        }
        DrawProgressBar(canvas, {8, 198, 304U, 8U}, 30U - (sec % 30U), 30U, t);
    }
    DrawSoftKeys(canvas, "Back:Home", "Enter:Lock/Unlk", "RFC6238", t);
}

void RenderMaps(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* m = shell.ActiveStateAs<offline_maps::MapTileViewer>();
    const ThemePalette& t = shell.Theme();
    canvas.FillRect({6, 48, 308U, 144U}, t.m_chromeBackground);
    for (std::int32_t gx = 6; gx <= 314; gx += 32)
    {
        canvas.DrawVLine(gx, 48, 144, t.m_divider);
    }
    for (std::int32_t gy = 48; gy <= 192; gy += 32)
    {
        canvas.DrawHLine(6, gy, 308, t.m_divider);
    }
    canvas.FillRect({156, 116, 8U, 8U}, t.m_readyOk);
    canvas.FillRect({120, 92, 6U, 6U}, t.m_pendingAmber);
    if (m != nullptr)
    {
        std::array<char, 44U> coords{};
        foundation::BufferWriter cw{coords};
        cw.write("Z").write_u64(m->GetZoom()).write(" LAT:").write_i64(m->GetCenterLatE7() / 10000);
        DrawClippedText(canvas, {8, 198, 304U, 12U}, cw.view(), t.m_accentLink);
    }
    DrawSoftKeys(canvas, "Back:Home", "Enter:Zoom+", "Arrows:Pan", t);
}

void RenderMedia(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    const auto* d = shell.ActiveStateAs<media_player::MediaDeckModel>();
    const ThemePalette& t = shell.Theme();
    if (d != nullptr && d->CurrentTrack().has_value())
    {
        const auto tr = d->CurrentTrack().value();
        DrawClippedText(canvas, {12, 64, 296U, 14U}, tr.title.view(), t.m_textPrimary);
        DrawProgressBar(canvas, {12, 108, 296U, 12U}, d->PositionMs(), tr.durationMs, t);
        const bool playing = (d->GetPlaybackState() == media_player::PlaybackState::Playing);
        DrawClippedText(canvas, {12, 134, 296U, 12U}, playing ? "PLAYING" : "PAUSED", t.m_readyOk);
    }
    DrawSoftKeys(canvas, "Back:Home", "Enter:Play/Ps", "R:Next", t);
}

} // namespace

void InitUtilityView(DesktopShell& shell, ActiveAppId appId, std::uint64_t nowMs) noexcept
{
    if (appId == ActiveAppId::PocketPim)
    {
        auto* p = shell.EmplaceActiveState<pocket_pim::PimNotebookModel>();
        (void)p->AddContact("Alex Node", "@alex", "+1-555-0101");
        (void)p->AddNote("Field Plan", "Check LoRa antenna SWR", 1U);
        (void)p->AddTask("Verify OTA flash", 1U, 1U);
        (void)p->AddEvent(1U, 600U, 30U, "Mesh Sync Check");
    }
    else if (appId == ActiveAppId::BookReader)
    {
        auto* b = shell.EmplaceActiveState<book_reader::BookReaderEngine>();
        (void)b->LoadDocument("Gearbox6 Guide",
                              "# Overview\nPortable C++20 bare-metal OS for T-Deck Plus.\n"
                              "Static pools only. Zero heap fragmentation.\n"
                              "Use arrows to navigate and Tab for RU/EN.");
    }
    else if (appId == ActiveAppId::SecurityVault)
    {
        auto* v = shell.EmplaceActiveState<security_vault::TotpVaultModel>();
        const std::string_view pass{"gearbox"};
        const std::span<const std::uint8_t> passBytes{
            reinterpret_cast<const std::uint8_t*>(pass.data()), pass.size()};
        (void)v->Initialize(passBytes, kVaultDemoSalt, 1U, 60000ULL, nowMs);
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
        auto* b = shell.ActiveStateAs<book_reader::BookReaderEngine>();
        if (b != nullptr && (ev.key == ShellKey::Right || ev.key == ShellKey::Down))
        {
            (void)b->NextPage();
        }
        else if (b != nullptr && (ev.key == ShellKey::Left || ev.key == ShellKey::Up))
        {
            (void)b->PrevPage();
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
        auto* d = shell.ActiveStateAs<media_player::MediaDeckModel>();
        if (d != nullptr)
        {
            d->AdvanceMs(16U);
        }
    }
    else if (shell.CurrentApp() == ActiveAppId::SecurityVault)
    {
        auto* v = shell.ActiveStateAs<security_vault::TotpVaultModel>();
        if (v != nullptr)
        {
            (void)v->Tick(nowMs);
        }
    }
}

void RenderUtilityView(const DesktopShell& shell, Rgb565Canvas& canvas) noexcept
{
    switch (shell.CurrentApp())
    {
    case ActiveAppId::PocketPim:
        RenderPim(shell, canvas);
        break;
    case ActiveAppId::BookReader:
        RenderBooks(shell, canvas);
        break;
    case ActiveAppId::SecurityVault:
        RenderVault(shell, canvas);
        break;
    case ActiveAppId::OfflineMaps:
        RenderMaps(shell, canvas);
        break;
    case ActiveAppId::MediaPlayer:
        RenderMedia(shell, canvas);
        break;
    default:
        break;
    }
}

} // namespace gbx::apps::desktop_shell::views
