#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/BookReader/BookReaderEngine.hpp"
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
using book_reader::BookReaderEngine;

constexpr std::uint8_t kTabRead = 0U, kTabChapters = 1U, kTabMarks = 2U, kTabCount = 3U;
constexpr std::uint8_t kThemePaper = 0U, kThemeSepia = 1U, kThemeNight = 2U, kThemeCount = 3U;
constexpr std::uint16_t kCharsPerLine = 40U, kLinesPerPage = 8U;
constexpr std::size_t kVisibleListRows = 4U;

constexpr std::string_view kFieldManual = "# Overview\n"
                                          "Gearbox6 is a bare-metal C++20 OS for\n"
                                          "LilyGO T-Deck Plus on ESP32-S3.\n"
                                          "World0 runs static memory pools only.\n"
                                          "World1 runs sandboxed .gbx apps in\n"
                                          "isolated PSRAM TLSF arenas.\n"
                                          "Zero exceptions, zero RTTI, and zero\n"
                                          "unbounded heap allocation.\n"
                                          "# Radio Mesh\n"
                                          "SX1262 LoRa operates offline without\n"
                                          "cellular towers or internet access.\n"
                                          "Each node relays signed packets with\n"
                                          "RSSI telemetry and GPS coordinates.\n"
                                          "Use Offline Maps to track Alpha,\n"
                                          "Relay-2, and Camp beacons across\n"
                                          "long-range field links.\n"
                                          "# Security Vault\n"
                                          "The Vault stores TOTP 2FA secrets in\n"
                                          "encrypted static slots backed by a\n"
                                          "salted passphrase key derivation.\n"
                                          "Auto-lock wipes unlocked key material\n"
                                          "after timeout or manual lock.\n"
                                          "Never share Base32 seeds over public\n"
                                          "radio channels.\n"
                                          "# Recovery\n"
                                          "Bootloader A/B metadata selects the\n"
                                          "last verified firmware slot on boot.\n"
                                          "Hold Recovery during reset to enter\n"
                                          "maintenance mode, inspect flash CRC,\n"
                                          "or roll back an unbootable update.\n"
                                          "Host ASan and UBSan checks always run\n"
                                          "before flashing hardware images.\n";

struct BooksViewState
{
    BookReaderEngine engine{};
    std::uint8_t tab{kTabRead};
    std::uint8_t readTheme{kThemePaper};
};

void AddBookmarkAtPage(BooksViewState& st) noexcept
{
    const std::size_t pg = st.engine.GetCurrentPageIndex();
    std::array<char, 24U> buf{};
    foundation::BufferWriter bw{buf};
    bw.write("Page ").write_u64(pg + 1U);
    (void)st.engine.AddBookmark(pg, bw.view());
}

void EmitWrappedLines(UiBuilder& b, NodeId parent, std::string_view text,
                      std::uint16_t inkColor) noexcept
{
    std::size_t pos = 0U, emitted = 0U;
    while (pos < text.size() && emitted < kLinesPerPage)
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        std::string_view seg = text.substr(pos, end - pos);
        if (seg.empty())
            seg = " ";
        while (!seg.empty() && emitted < kLinesPerPage)
        {
            const std::size_t take = std::min<std::size_t>(seg.size(), kCharsPerLine);
            if (const NodeId ln = b.AddNode(parent, UiNodeKind::Label, 14, UiSizeMode::Fixed);
                ln != kInvalidNode)
            {
                auto& lnode = b.Tree().Node(ln);
                lnode.font = E72FontFace::Small13;
                lnode.customColor = inkColor;
                if (inkColor == 0x0000U)
                {
                    lnode.flags |= kFlagDarkBg;
                }
                b.SetTexts(ln, seg.substr(0U, take));
            }
            seg.remove_prefix(take);
            ++emitted;
        }
        pos = (nl == std::string_view::npos) ? text.size() : (nl + 1U);
    }
}

void BuildReadTabNodes(const BooksViewState& st, UiBuilder& b, NodeId body) noexcept
{
    const bool night = (st.readTheme == kThemeNight);
    AddTabStrip(b, body, {"Read", "Chapters", "Marks"}, kTabRead, !night);
    const std::uint16_t ink = night ? 0xEF7DU : (st.readTheme == kThemeSepia ? 0x51C3U : 0x0000U);
    const std::uint16_t meta = night ? 0x7EBFU : (st.readTheme == kThemeSepia ? 0x7306U : 0x4208U);
    const std::string_view tname =
        night ? "Night" : (st.readTheme == kThemeSepia ? "Sepia" : "Paper");
    if (const NodeId box =
            b.AddNode(body, night ? UiNodeKind::Panel : UiNodeKind::Paper, 0, UiSizeMode::Fill);
        box != kInvalidNode)
    {
        auto& bn = b.Tree().Node(box);
        bn.padX = 8;
        bn.padY = 4;
        bn.gap = 1;
        if (night)
        {
            bn.flags |= kFlagDarkBg;
            bn.alpha = 255U;
        }
        std::array<char, 48U> hdrBuf{};
        foundation::BufferWriter hw{hdrBuf};
        hw.write(st.engine.GetTitle())
            .write("  P")
            .write_u64(st.engine.GetCurrentPageIndex() + 1U)
            .write("/")
            .write_u64(st.engine.GetPageCount())
            .write("  ")
            .write(tname);
        if (const NodeId hNode = b.AddNode(box, UiNodeKind::Label, 15, UiSizeMode::Fixed);
            hNode != kInvalidNode)
        {
            b.Tree().Node(hNode).font = E72FontFace::Bold14;
            b.Tree().Node(hNode).customColor = meta;
            b.SetTexts(hNode, hw.view());
        }
        if (const NodeId div = b.AddNode(box, UiNodeKind::DottedDivider, 2, UiSizeMode::Fixed);
            div != kInvalidNode)
            b.Tree().Node(div).wMode = UiSizeMode::Fill;
        EmitWrappedLines(b, box, st.engine.GetPageText(st.engine.GetCurrentPageIndex()), ink);
    }
    if (const NodeId bar = b.AddNode(body, UiNodeKind::ProgressBar, 8, UiSizeMode::Fixed);
        bar != kInvalidNode)
    {
        b.Tree().Node(bar).i0 = static_cast<std::int32_t>(st.engine.GetProgressPercent());
        b.Tree().Node(bar).i1 = 100;
    }
    AddActionStrip(b, body, {"L/R:Page", "b:Mark", "t:Theme"});
}

void AddIndexRow(UiBuilder& b, NodeId parent, E72IconId icon, bool selected, std::string_view title,
                 std::size_t pageIdx) noexcept
{
    const NodeId row = b.AddNode(parent, UiNodeKind::ListRow, 36, UiSizeMode::Fixed);
    if (row == kInvalidNode)
        return;
    auto& rn = b.Tree().Node(row);
    rn.icon = icon;
    rn.iconSize = E72IconSize::S32;
    rn.font = E72FontFace::Row17;
    rn.i0 = 1;
    rn.i1 = 1;
    rn.flags |= selected ? kFlagSelected : kFlagDarkBg;
    std::array<char, 16U> pgBuf{};
    foundation::BufferWriter pw{pgBuf};
    pw.write("P").write_u64(pageIdx + 1U);
    b.SetTexts(row, title, pw.view());
}

void BuildChaptersTabNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                           NodeId body) noexcept
{
    AddTabStrip(b, body, {"Read", "Chapters", "Marks"}, kTabChapters, st.readTheme != kThemeNight);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const std::size_t count = st.engine.GetChapterCount();
    const std::size_t cur = (count > 0U) ? std::min(shell.ActiveCursor(), count - 1U) : 0U;
    const std::size_t first = (cur >= kVisibleListRows) ? (cur - kVisibleListRows + 1U) : 0U;
    for (std::size_t r = 0U; r < kVisibleListRows && (first + r) < count; ++r)
    {
        const std::size_t idx = first + r;
        if (const auto ch = st.engine.GetChapterAt(idx); ch.has_value())
            AddIndexRow(b, paper, E72IconId::Reader, idx == cur, ch.value().title.view(),
                        ch.value().pageIndex);
    }
    AddActionStrip(b, body, {"Enter:Open", "Tab:Marks"});
}

void BuildMarksTabNodes(const DesktopShell& shell, const BooksViewState& st, UiBuilder& b,
                        NodeId body) noexcept
{
    AddTabStrip(b, body, {"Read", "Chapters", "Marks"}, kTabMarks, st.readTheme != kThemeNight);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    const std::size_t count = st.engine.GetBookmarkCount();
    if (count == 0U)
    {
        if (const NodeId empty = b.AddNode(paper, UiNodeKind::Label, 32, UiSizeMode::Fixed);
            empty != kInvalidNode)
        {
            b.Tree().Node(empty).font = E72FontFace::Grid14;
            b.Tree().Node(empty).flags |= kFlagDarkBg;
            b.SetTexts(empty, "  No bookmarks. Press b in Read.");
        }
    }
    else
    {
        const std::size_t cur = std::min(shell.ActiveCursor(), count - 1U);
        const std::size_t first = (cur >= kVisibleListRows) ? (cur - kVisibleListRows + 1U) : 0U;
        for (std::size_t r = 0U; r < kVisibleListRows && (first + r) < count; ++r)
        {
            const std::size_t idx = first + r;
            if (const auto bm = st.engine.GetBookmarkAt(idx); bm.has_value())
                AddIndexRow(b, paper, E72IconId::Notes, idx == cur, bm.value().label.view(),
                            bm.value().pageIndex);
        }
    }
    AddActionStrip(b, body, {"Enter:Jump", "d:Del", "b:Mark"});
}

} // namespace

void InitBooksView(DesktopShell& shell, std::uint64_t) noexcept
{
    auto* st = shell.EmplaceActiveState<BooksViewState>();
    (void)st->engine.LoadDocument("Gearbox6 Field Manual", kFieldManual, kCharsPerLine,
                                  kLinesPerPage);
    (void)st->engine.AddBookmark(0U, "Overview");
    shell.SetActiveCursor(0U);
}

void HandleBooksInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = shell.ActiveStateAs<BooksViewState>();
    if (st == nullptr)
        return;
    if (ev.key == ShellKey::Tab)
    {
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % kTabCount);
        shell.SetActiveCursor(0U);
        return;
    }
    if (st->tab == kTabRead)
    {
        if (ev.key == ShellKey::Right || ev.key == ShellKey::Down)
            (void)st->engine.NextPage();
        else if (ev.key == ShellKey::Left || ev.key == ShellKey::Up)
            (void)st->engine.PrevPage();
        else if (ev.key == ShellKey::Char && (ev.ascii == 'b' || ev.ascii == 'B'))
            AddBookmarkAtPage(*st);
        else if (ev.key == ShellKey::Char && (ev.ascii == 't' || ev.ascii == 'T'))
            st->readTheme = static_cast<std::uint8_t>((st->readTheme + 1U) % kThemeCount);
        return;
    }
    if (st->tab == kTabChapters)
    {
        const std::size_t n = st->engine.GetChapterCount();
        if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
            StepCursor(shell, ev.key, n);
        else if (ev.key == ShellKey::Enter && n > 0U)
        {
            (void)st->engine.GoToChapter(std::min(shell.ActiveCursor(), n - 1U));
            st->tab = kTabRead;
        }
        return;
    }
    const std::size_t n = st->engine.GetBookmarkCount();
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        StepCursor(shell, ev.key, n);
    else if (ev.key == ShellKey::Enter && n > 0U)
    {
        if (const auto bm = st->engine.GetBookmarkAt(std::min(shell.ActiveCursor(), n - 1U));
            bm.has_value())
        {
            (void)st->engine.GoToPage(bm.value().pageIndex);
            st->tab = kTabRead;
        }
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'd' || ev.ascii == 'D') && n > 0U)
    {
        const std::size_t cur = std::min(shell.ActiveCursor(), n - 1U);
        if (const auto bm = st->engine.GetBookmarkAt(cur); bm.has_value())
            (void)st->engine.RemoveBookmark(bm.value().id);
        const std::size_t next = st->engine.GetBookmarkCount();
        shell.SetActiveCursor((next > 0U) ? std::min(cur, next - 1U) : 0U);
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'b' || ev.ascii == 'B'))
        AddBookmarkAtPage(*st);
}

void BuildBooksNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<BooksViewState>();
    if (st == nullptr)
        return;
    if (st->tab == kTabRead)
        BuildReadTabNodes(*st, b, body);
    else if (st->tab == kTabChapters)
        BuildChaptersTabNodes(shell, *st, b, body);
    else
        BuildMarksTabNodes(shell, *st, b, body);
}

} // namespace gbx::apps::desktop_shell::views
