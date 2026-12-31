/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellBooksTabs.cpp
 * BookReader library, Paper/Sepia/Night reading tabs, and TOC/bookmarks views.
 */
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellBooksState.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Applications/BookReader/BookLibraryVfs.hpp"
#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views::books_detail
{
namespace
{

using api::graphics::Rgb565Canvas;

void DrawSepiaBackdrop(const void*, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                       std::int32_t w, std::int32_t h) noexcept
{
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0xF75AU));
    if (h >= 24)
    {
        E72Renderer::FillRoundGradV(canvas, x, y + h - 22, w, 22, 0, E72Renderer::C565(0xF75AU),
                                    E72Renderer::C565(0xDE75U));
        E72Renderer::FillRect(canvas, x, y + h - 22, w, 1, E72Renderer::C565(0xCD93U));
    }
    const std::int32_t rx = x + w - 26;
    E72Renderer::FillRect(canvas, rx, y, 13, 21, E72Renderer::C565(0xC227U));
    E72Renderer::FillRect(canvas, rx + 1, y, 1, 18, E72Renderer::C565(0xEAEEU));
    E72Renderer::FillRect(canvas, rx + 5, y + 18, 3, 3, E72Renderer::C565(0xF75AU));
}

PixelViewportCallback g_sepiaBackdrop{DrawSepiaBackdrop, nullptr};

void BuildReadingBody(UiBuilder& b, NodeId box, const std::array<std::string_view, 6U>& lines,
                      std::uint16_t page, std::uint16_t hdrCol, std::uint16_t inkCol,
                      bool accentBar) noexcept
{
    const NodeId h = b.AddNode(box, UiNodeKind::Label, 16, UiSizeMode::Fixed);
    if (h != kInvalidNode)
        b.Tree().Node(h).font = E72FontFace::Bold14, b.Tree().Node(h).customColor = hdrCol,
        b.SetTexts(h, "Chapter 4 · Signal");
    if (const NodeId d = b.AddNode(box, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed);
        d != kInvalidNode)
        b.Tree().Node(d).wMode = UiSizeMode::Fill;
    for (const auto line : lines)
        if (const NodeId ln = b.AddNode(box, UiNodeKind::Label, 18, UiSizeMode::Fixed);
            ln != kInvalidNode)
            b.Tree().Node(ln).font = E72FontFace::Title16, b.Tree().Node(ln).customColor = inkCol,
            b.SetTexts(ln, line);
    const NodeId foot = b.AddNode(box, UiNodeKind::HStack, 20, UiSizeMode::Fixed);
    if (foot == kInvalidNode)
    {
        return;
    }
    if (const NodeId bar = b.AddNode(foot, UiNodeKind::ProgressBar, 14, UiSizeMode::Fixed);
        bar != kInvalidNode)
    {
        auto& bn = b.Tree().Node(bar);
        bn.wMode = UiSizeMode::Fill;
        bn.i0 = static_cast<std::int32_t>(page);
        bn.i1 = static_cast<std::int32_t>(kTotalPages);
        bn.flags |= accentBar ? kFlagAccent : kFlagNone;
    }
    if (const NodeId pg = b.AddNode(foot, UiNodeKind::Label, 20, UiSizeMode::Fixed);
        pg != kInvalidNode)
    {
        auto& pn = b.Tree().Node(pg);
        pn.wMode = UiSizeMode::Fixed;
        pn.fixedW = 104;
        pn.font = E72FontFace::Small13;
        pn.align = E72TextAlign::End;
        pn.customColor = inkCol;
        const std::uint32_t pct = (static_cast<std::uint32_t>(page) * 100U + kTotalPages / 2U) /
                                  static_cast<std::uint32_t>(kTotalPages);
        std::array<char, 24U> pBuf{};
        foundation::BufferWriter pw{pBuf};
        pw.write_u64(page)
            .write(" / ")
            .write_u64(kTotalPages)
            .write(" · ")
            .write_u64(pct)
            .write("%");
        b.SetTexts(pg, pw.view());
    }
}

} // namespace

void BuildLibraryNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Library", "Paper", "Sepia", "Chapters"}, kTabLibrary);
    if (const NodeId hdr = b.AddNode(body, UiNodeKind::Label, 16, UiSizeMode::Fixed);
        hdr != kInvalidNode)
    {
        auto& hn = b.Tree().Node(hdr);
        hn.font = E72FontFace::Small13;
        hn.align = E72TextAlign::End;
        hn.customColor = 0xDEDBU;
        b.SetTexts(hdr, "SD:/books   ");
    }
    const auto* lib = (shell.LiveContext() != nullptr) ? shell.LiveContext()->books : nullptr;
    const bool isLive = (lib != nullptr);
    const bool liveLib = (isLive && lib->BookCount() > 0U);
    if (isLive && !liveLib)
    {
        const NodeId emp = b.AddNode(body, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        b.Tree().Node(emp).align = E72TextAlign::Center;
        b.SetTexts(emp, shell.Tr("No books in /sd/books", "Нет книг в /sd/books"));
        return;
    }
    const std::size_t count = liveLib ? lib->BookCount() : kBooks.size();
    const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U);
    const std::size_t vis = std::min<std::size_t>(count, 4U);
    const std::size_t first = (cur >= vis) ? (cur - vis + 1U) : 0U;
    auto& sc = SharedScratch();
    for (std::size_t v = 0U; v < vis && (first + v) < count; ++v)
    {
        const std::size_t i = first + v;
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 38, UiSizeMode::Fixed);
        if (row == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(row);
        rn.icon = E72IconId::Reader;
        rn.iconSize = E72IconSize::S24;
        rn.font = E72FontFace::Row17;
        rn.i0 = 1;
        rn.i1 = 1;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        if (liveLib)
        {
            const auto* entry = lib->BookAt(i);
            std::array<char, 20U> szBuf{};
            const std::string_view szText = (entry != nullptr)
                                                ? foundation::BufferWriter{szBuf}
                                                      .write_u64((entry->sizeBytes + 1023U) / 1024U)
                                                      .write(" KB")
                                                      .view()
                                                : "";
            (void)sc.labels[v].assign(szText);
            b.SetTexts(row, entry != nullptr ? entry->filename.view() : "", sc.labels[v].view(),
                       entry != nullptr ? entry->path.view() : "");
        }
        else
        {
            b.SetTexts(row, kBooks[i].title, kBooks[i].pct, kBooks[i].meta);
        }
    }
    auto& sb = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 46, 6, 168));
    sb.i0 = static_cast<std::int32_t>(vis);
    sb.i1 = static_cast<std::int32_t>(liveLib ? count : 12U);
    sb.i2 = static_cast<std::int32_t>(first);
}

void BuildReadingTabNodes(const BooksViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const bool sepia = (st.tab == kTabSepia);
    const bool night = sepia && st.nightMode;
    AddTabStrip(b, body, {"Library", "Paper", "Sepia", "Chapters"}, st.tab, !night);
    NodeId box = kInvalidNode;
    if (night)
    {
        box = b.AddNode(body, UiNodeKind::Panel, 0, UiSizeMode::Fill);
        if (box != kInvalidNode)
        {
            b.Tree().Node(box).flags |= kFlagDarkBg;
            b.Tree().Node(box).alpha = 255U;
        }
    }
    else if (sepia)
    {
        const NodeId ov = b.AddNode(body, UiNodeKind::Overlay, 0, UiSizeMode::Fill);
        if (const NodeId bg = b.AddNode(ov, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill);
            bg != kInvalidNode)
        {
            b.Tree().Node(bg).flags |= kFlagAccent;
            b.Tree().Node(bg).userData = &g_sepiaBackdrop;
        }
        box = b.AddNode(ov, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    }
    else
    {
        box = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    }
    if (box == kInvalidNode)
    {
        return;
    }
    auto& bn = b.Tree().Node(box);
    bn.padX = 12;
    bn.padY = 4;
    bn.gap = 2;
    const std::uint16_t pg = sepia ? st.sepiaPage : st.paperPage;
    static constexpr std::array<std::string_view, 6U> kAltLines{
        "Morning mist clung to the breakwater.", "Far north, the beacon blinked twice.",
        "Mara logged the frequency in pencil.",  "144.800 MHz — APRS packet clear.",
        "She zipped her parka and stepped out",  "onto the wet timber of the jetty."};
    const auto& lines = (pg != kPaperPage && pg != kSepiaPage && (pg % 3U) == 0U)
                            ? kAltLines
                            : (sepia ? kSepiaLines : kPaperLines);
    BuildReadingBody(b, box, lines, pg, night ? 0xE5AFU : (sepia ? 0x7A85U : 0x51AEU),
                     night ? 0xE6F9U : (sepia ? 0x2923U : 0x20E4U), sepia);
}

void BuildChaptersTabNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                           NodeId body) noexcept
{
    AddTabStrip(b, body, {"Chapters", "Bookmarks"}, st.tocSubTab);
    const bool marks = (st.tocSubTab != 0U);
    const std::size_t count = marks ? kBookmarks.size() : kChapters.size();
    const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U);
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto& item = marks ? kBookmarks[i] : kChapters[i];
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        if (row == kInvalidNode)
        {
            continue;
        }
        auto& rn = b.Tree().Node(row);
        rn.font = E72FontFace::Row17;
        rn.i0 = 1;
        rn.i1 = 0;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        b.SetTexts(row, item.label, item.pageText);
    }
    auto& sb = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 46, 6, 168));
    sb.i0 = static_cast<std::int32_t>(count);
    sb.i1 = marks ? static_cast<std::int32_t>(count) : 15;
    sb.i2 = 0;
}

} // namespace gbx::apps::desktop_shell::views::books_detail

namespace gbx::apps::desktop_shell::views
{
namespace
{
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
void AddPimCardRow(UiBuilder& b, NodeId p, std::int16_t h, E72IconId ic, E72IconSize isz,
                   E72FontFace f, std::int32_t div, bool sel, std::string_view t0,
                   std::string_view t1 = {}, std::string_view t2 = {}) noexcept
{
    const NodeId row = b.AddNode(p, UiNodeKind::ListRow, h, UiSizeMode::Fixed);
    auto& rn = b.Tree().Node(row);
    rn.icon = ic, rn.iconSize = isz, rn.font = f, rn.i0 = div, rn.i1 = 1;
    rn.flags |= sel ? kFlagSelected : kFlagNone, b.SetTexts(row, t0, t1, t2);
}
} // namespace

void BuildContactsListNodes(UiBuilder& b, NodeId body, std::span<const std::string_view> names,
                            std::size_t cur, std::string_view search) noexcept
{
    constexpr std::size_t kVis = 5U;
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    const std::size_t first = cur >= kVis ? cur - kVis + 1U : 0U;
    for (std::size_t r = 0U; r < kVis && first + r < names.size(); ++r)
    {
        AddPimCardRow(b, list, 32, E72IconId::Contacts, E72IconSize::S24, E72FontFace::Row17, 1,
                      first + r == cur, names[first + r]);
    }
    if (names.size() > kVis)
    {
        auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 27, 6, 154));
        sn.i0 = 5, sn.i1 = static_cast<std::int32_t>(names.size()),
        sn.i2 = static_cast<std::int32_t>(first);
    }
    b.SetTexts(b.AddNode(body, UiNodeKind::SearchBar, 29, UiSizeMode::Fixed), search,
               "Search contacts...");
}
void BuildContactCardNodes(UiBuilder& b, NodeId body, std::string_view name, std::string_view role,
                           std::span<const std::string_view> vals, std::size_t cur, bool optOpen,
                           std::size_t optCur) noexcept
{
    AddPimCardRow(b, body, 46, E72IconId::Contacts, E72IconSize::S32, E72FontFace::Row17, 0, false,
                  name, "", role);
    for (std::size_t i = 0U; i < std::min<std::size_t>(vals.size(), 5U); ++i)
    {
        AddPimCardRow(b, body, 29, app_seeds::kCardIcons[i], E72IconSize::S24, E72FontFace::Title16,
                      1, i == cur, vals[i], app_seeds::kCardLabels[i]);
    }
    optOpen ? AddPopupOverlay(b, body, app_seeds::kContactOpts, optCur, 3, 164) : void();
}
void BuildContactEditNodes(UiBuilder& b, NodeId body, std::span<const std::string_view> vals,
                           std::size_t foc) noexcept
{
    for (std::size_t i = 0U; i < std::min<std::size_t>(vals.size(), 6U); ++i)
    {
        AddFormRow(b, body, app_seeds::kEditLabels[i], vals[i], app_seeds::kEditLabels[i], i == foc,
                   72, false, 30);
    }
}
void BuildEventDetailNodes(UiBuilder& b, NodeId body, std::span<const std::string_view> vals,
                           std::size_t cur) noexcept
{
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    for (std::size_t i = 0U; i < std::min<std::size_t>(vals.size(), 7U); ++i)
    {
        AddFormRow(b, paper, app_seeds::kEventLabels[i], vals[i], "", i == cur, 74, true, 27);
    }
}

void SeedPimDefaults(pocket_pim::PimNotebookModel& m,
                     std::array<std::array<foundation::StaticString<31U>, 4U>,
                                pocket_pim::PimNotebookModel::kMaxContacts>& meta) noexcept
{
    constexpr std::string_view kN[5]{"Ada Brooks", "Adrian Chen", "Alan Bell", "Alexey Morozov",
                                     "Alina Petrova"};
    constexpr std::string_view kH[5]{"@ada_b", "@adrian_c", "@alan_b", "@alexey_m", "@alina_p"};
    constexpr std::string_view kP[5]{"+7 999 014-81-02", "+7 999 014-81-15", "+7 999 014-81-44",
                                     "+7 999 014-82-10", "+7 999 014-82-77"};
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        (void)m.AddContact(kN[i], kH[i], kP[i]),
            (void)meta[i][0].assign("Gearbox · Radio engineer"),
            (void)meta[i][1].assign("!k3pl94b2"), (void)meta[i][2].assign("alexey@gearbox.local"),
            (void)meta[i][3].assign("Field Ops");
    }
    (void)m.AddNote("Field Plan", "Check LoRa antenna SWR on roof mast.", 1U),
        (void)m.AddNote("Antenna SWR", "433MHz 1.2:1; 868MHz whip 1.4:1.", 1U),
        (void)m.AddNote("Frequencies", "EU868 Ch0 868.100 SF7 BW125.", 2U),
        (void)m.AddNote("Relay Map", "Ridge Gate repeater at 84% battery.", 3U),
        (void)m.AddTask("Print review notes", 1U, 1U), (void)m.AddTask("Send field log", 2U, 2U),
        (void)m.SetTaskCompleted(m.AddTask("Book Studio 2", 1U, 1U).value_or(0U), true),
        (void)m.AddTask("Test spare battery", 2U, 3U), (void)m.AddTask("Update relay map", 3U, 4U),
        (void)m.AddEvent(5U, 570U, 30U, "Relay Check"),
        (void)m.AddEvent(5U, 780U, 90U, "Design Review"),
        (void)m.AddEvent(5U, 1050U, 60U, "Field Sync"),
        (void)m.AddEvent(5U, 1140U, 60U, "Battery Charge");
}

} // namespace gbx::apps::desktop_shell::views
