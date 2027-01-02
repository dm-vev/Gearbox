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

void DrawReaderBackdrop(const void* ctx, Rgb565Canvas& canvas, std::int32_t x, std::int32_t y,
                        std::int32_t w, std::int32_t h) noexcept
{
    const auto mode = reinterpret_cast<std::uintptr_t>(ctx);
    const std::int32_t pageH = std::max<std::int32_t>(h - 21, 16);
    if (mode == 2U)
    {
        return E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0x0841U)),
               E72Renderer::FillRect(canvas, x, y + pageH, w, 21, E72Renderer::C565(0x2104U));
    }
    const bool sepia = (mode == 1U);
    E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(sepia ? 0xBD31U : 0x8410U)),
        E72Renderer::FillRect(canvas, x + 10, y, w - 10, pageH - 1,
                              E72Renderer::C565(sepia ? 0xF75AU : 0xFFFFU)),
        E72Renderer::FillRect(canvas, x + 10, y + pageH - 1, w - 10, 1, E72Renderer::C565(0xAD55U));
    if (sepia)
    {
        const std::int32_t rx = x + w - 26;
        E72Renderer::FillRect(canvas, rx, y, 13, 21, E72Renderer::C565(0xC227U)),
            E72Renderer::FillRect(canvas, rx + 1, y, 1, 18, E72Renderer::C565(0xEAEEU)),
            E72Renderer::FillRect(canvas, rx + 5, y + 18, 3, 3, E72Renderer::C565(0xF75AU));
    }
}
std::array<PixelViewportCallback, 3U> g_readerBgs{
    {{DrawReaderBackdrop, reinterpret_cast<const void*>(0U)},
     {DrawReaderBackdrop, reinterpret_cast<const void*>(1U)},
     {DrawReaderBackdrop, reinterpret_cast<const void*>(2U)}}};
void AddBookLabel(UiBuilder& b, NodeId p, std::int16_t h, E72FontFace f, std::uint16_t col,
                  std::string_view t, std::int16_t fw = 0,
                  E72TextAlign al = E72TextAlign::Start) noexcept
{
    const NodeId n = b.AddNode(p, UiNodeKind::Label, h, UiSizeMode::Fixed);
    auto& nd = b.Tree().Node(n);
    nd.font = f, nd.customColor = col, nd.align = al,
    nd.wMode = (fw > 0) ? UiSizeMode::Fixed : UiSizeMode::Fill, nd.fixedW = fw, b.SetTexts(n, t);
}
void BuildE72ReadingPage(UiBuilder& b, NodeId box, std::string_view heading,
                         const std::array<std::string_view, 6U>& lines, std::uint16_t page,
                         std::uint16_t totalPages, std::uint16_t hdrCol,
                         std::uint16_t inkCol) noexcept
{
    const NodeId pb = b.AddNode(box, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(pb);
    pn.padX = 18, pn.padY = 8, pn.gap = 3;
    AddBookLabel(b, pb, 22, E72FontFace::Row17, hdrCol, heading);
    for (const auto line : lines)
    {
        AddBookLabel(b, pb, 17, E72FontFace::Small13, inkCol, line);
    }
    const NodeId foot = b.AddNode(box, UiNodeKind::HStack, 21, UiSizeMode::Fixed);
    if (foot == kInvalidNode || totalPages == 0U)
    {
        return;
    }
    b.Tree().Node(foot).padX = 4;
    std::array<char, 16U> pgBuf{}, pctBuf{};
    const std::uint32_t pct = (static_cast<std::uint32_t>(page) * 100U + totalPages / 2U) /
                              static_cast<std::uint32_t>(totalPages);
    AddBookLabel(
        b, foot, 21, E72FontFace::Row17, 0xFFFFU,
        foundation::BufferWriter{pgBuf}.write_u64(page).write("/").write_u64(totalPages).view(),
        104);
    AddBookLabel(b, foot, 21, E72FontFace::Row17, 0xFFFFU,
                 foundation::BufferWriter{pctBuf}.write_u64(pct).write("%").view(), 104,
                 E72TextAlign::Center);
}
void AddEmptyRow(UiBuilder& b, NodeId body, std::string_view t0, std::string_view t2 = {}) noexcept
{
    const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 40, UiSizeMode::Fixed);
    b.Tree().Node(row).font = E72FontFace::Row17, b.SetTexts(row, t0, "", t2);
}

} // namespace

void BuildLibraryNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Library", "Paper", "Sepia", "Chapters"}, kTabLibrary);
    AddBookLabel(b, body, 16, E72FontFace::Small13, 0xDEDBU, "SD:/books/  ", 0, E72TextAlign::End);
    const auto* lib = shell.LiveContext() ? shell.LiveContext()->books : nullptr;
    const std::size_t count = lib ? lib->BookCount() : kBooks.size();
    if (lib && count == 0U)
    {
        return AddEmptyRow(b, body, "No books in /sd/books", "Place .txt/.epub in /sd/books");
    }
    const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U),
                      vis = std::min<std::size_t>(count, 4U),
                      first = (cur >= vis) ? (cur - vis + 1U) : 0U;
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
        rn.icon = E72IconId::Reader, rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17,
        rn.i0 = 1, rn.i1 = 1, rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        if (!lib)
        {
            b.SetTexts(row, kBooks[i].title, kBooks[i].pct, kBooks[i].meta);
            continue;
        }
        const auto* e = lib->BookAt(i);
        std::array<char, 20U> sb{};
        (void)sc.labels[v].assign(e ? foundation::BufferWriter{sb}
                                          .write_u64((e->sizeBytes + 1023U) / 1024U)
                                          .write(" KB")
                                          .view()
                                    : "");
        b.SetTexts(row, e ? e->filename.view() : "", sc.labels[v].view(), e ? e->path.view() : "");
    }
    AddAppScrollbar(b, body, 46, 168, vis, lib ? count : 12U, first);
}

void BuildReadingTabNodes(const BooksViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const bool sepia = (st.tab == kTabSepia), night = sepia && st.nightMode;
    const NodeId ov = b.AddNode(body, UiNodeKind::Overlay, 0, UiSizeMode::Fill);
    const NodeId bg = b.AddNode(ov, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill);
    b.Tree().Node(bg).flags |= kFlagAccent,
        b.Tree().Node(bg).userData = &g_readerBgs[night ? 2U : (sepia ? 1U : 0U)];
    const NodeId box = b.AddNode(ov, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    if (box == kInvalidNode)
    {
        return;
    }
    const std::uint16_t hc = night ? 0xE5AFU : (sepia ? 0x7A85U : 0x38AEU),
                        ic = night ? 0xE6F9U : (sepia ? 0x2923U : 0x2104U);
    if (!st.liveMode)
    {
        return BuildE72ReadingPage(b, box, "Chapter 4 · Signal", sepia ? kSepiaLines : kPaperLines,
                                   sepia ? st.sepiaPage : st.paperPage, kTotalPages, hc, ic);
    }
    if (!st.hasBookLoaded || st.engine.GetPageCount() == 0U)
    {
        const std::array<std::string_view, 6U> e{
            "No book open — place .txt/.epub", "in /sd/books", "", "", "", ""};
        return BuildE72ReadingPage(b, box, "Book Reader", e, 0U, 0U, hc, ic);
    }
    auto& sc = SharedScratch();
    const std::size_t pgIdx = st.engine.GetCurrentPageIndex();
    std::array<std::string_view, 6U> liveLines{};
    WrapPageLines(st.engine.GetPageText(pgIdx), sc, liveLines);
    CopyActiveChapterHeading(st.engine, pgIdx, sc.labels[7U]);
    BuildE72ReadingPage(b, box, sc.labels[7U].view(), liveLines,
                        static_cast<std::uint16_t>(pgIdx + 1U),
                        static_cast<std::uint16_t>(st.engine.GetPageCount()), hc, ic);
}

void BuildChaptersTabNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                           NodeId body) noexcept
{
    AddTabStrip(b, body, {"Chapters", "Bookmarks"}, st.tocSubTab);
    const bool marks = (st.tocSubTab != 0U);
    const std::size_t count =
        st.liveMode ? (marks ? st.engine.GetBookmarkCount() : st.engine.GetChapterCount())
                    : (marks ? kBookmarks.size() : kChapters.size());
    if (st.liveMode && count == 0U)
    {
        return AddEmptyRow(b, body, marks ? "No bookmarks saved" : "No chapters found");
    }
    const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U),
                      vis = std::min<std::size_t>(count, 5U),
                      first = (cur >= vis) ? (cur - vis + 1U) : 0U;
    auto& sc = SharedScratch();
    for (std::size_t v = 0U; v < vis && (first + v) < count; ++v)
    {
        const std::size_t i = first + v;
        const NodeId row = b.AddNode(body, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(row);
        rn.font = E72FontFace::Row17, rn.i0 = 1, rn.i1 = 0,
        rn.flags |= (i == cur) ? kFlagSelected : kFlagNone;
        if (!st.liveMode)
        {
            const auto& item = marks ? kBookmarks[i] : kChapters[i];
            b.SetTexts(row, item.label, item.pageText);
            continue;
        }
        std::array<char, 12U> pb{};
        const auto bm = marks ? st.engine.GetBookmarkAt(i)
                              : decltype(st.engine.GetBookmarkAt(i)){
                                    foundation::unexpected(foundation::Status{})};
        const auto ch =
            !marks
                ? st.engine.GetChapterAt(i)
                : decltype(st.engine.GetChapterAt(i)){foundation::unexpected(foundation::Status{})};
        const std::uint16_t pg = bm ? bm->pageIndex : (ch ? ch->pageIndex : 0U);
        (void)sc.labels[v].assign(foundation::BufferWriter{pb}.write_u64(pg + 1U).view());
        b.SetTexts(row, bm ? bm->label.view() : (ch ? ch->title.view() : std::string_view{}),
                   sc.labels[v].view());
    }
    AddAppScrollbar(b, body, 46, 168, vis, st.liveMode ? count : (marks ? count : 15U), first);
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

void BuildPimNotesTasksList(UiBuilder& b, NodeId body, const pocket_pim::PimNotebookModel& m,
                            std::size_t cur, bool isT, bool creating,
                            std::string_view draft) noexcept
{
    constexpr std::string_view kDue[4]{"Today", "Tomorrow", "+2d", "+3d"};
    const std::size_t cnt = isT ? m.GetTaskCount() : m.GetNoteCount();
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    for (std::size_t i = cur >= 5U ? cur - 4U : 0U, r = 0U; r < 5U && i < cnt; ++i, ++r)
    {
        const NodeId row = b.AddNode(paper, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(row);
        rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17, rn.i0 = rn.i1 = 1;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagDarkBg;
        rn.icon = (isT && (i & 1U)) ? E72IconId::Calendar : E72IconId::Notes;
        const auto tk = m.GetTaskAt(i);
        const auto nt = m.GetNoteAt(i);
        (isT ? bool(tk) : bool(nt))
            ? (rn.flags |= (isT && tk->completed) ? kFlagExpanded : kFlagNone,
               b.SetTexts(row, isT ? tk->title.view() : nt->title.view(),
                          kDue[((isT ? tk->dueDayKey : nt->updatedDayKey) - 1U) % 4U]))
            : void();
    }
    creating
        ? AddSymbianInput(b, body, draft, isT ? "New task title..." : "New note title...", true)
        : void();
}

} // namespace gbx::apps::desktop_shell::views
