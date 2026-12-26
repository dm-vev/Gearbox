#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>

#include "gbx/Applications/FileManager/FileBrowserModel.hpp"
#include "gbx/Applications/Terminal/Vt100TerminalCore.hpp"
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
using file_manager::ClipboardOp;
using file_manager::FileBrowserModel;
using file_manager::FileKind;
using file_manager::SortMode;

struct FilesViewState
{
    FileBrowserModel model{};
    std::uint8_t tab{0U};
};

constexpr std::array<std::string_view, 4U> kSortNames{"Name", "Name", "Size", "Type"};
constexpr std::array<std::string_view, 3U> kKindNames{"Directory", "File", "Device"};
constexpr std::array<std::string_view, 3U> kClipNames{"None", "Copy", "Move"};
constexpr std::array<std::string_view, 3U> kThemeNames{"Graphite", "Topaz", "Silver"};

[[nodiscard]] NodeId MakePanel(UiBuilder& b, NodeId body, std::uint8_t px, std::uint8_t py,
                               std::uint8_t gap = 0U) noexcept
{
    const NodeId panel = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(panel).padX = px;
    b.Tree().Node(panel).padY = py;
    b.Tree().Node(panel).gap = gap;
    return panel;
}

void BuildFilesBrowse(const DesktopShell& shell, const FileBrowserModel& fb, UiBuilder& b,
                      NodeId body) noexcept
{
    auto& sc = SharedScratch();
    AddTabStrip(b, body, {"Browse", "Info", "Clip"}, 0U);
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    b.Tree().Node(hdr).icon = E72IconId::Folder;
    b.SetTexts(hdr, fb.CurrentPath(),
               kSortNames[static_cast<std::size_t>(fb.CurrentSortMode()) % 4U]);
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    const std::size_t total = fb.VisibleCount();
    const std::size_t sel = std::min(shell.ActiveCursor(), total > 0U ? total - 1U : 0U);
    const std::size_t top = (sel >= 4U) ? (sel - 3U) : 0U;
    for (std::size_t row = 0U; row < 4U && (top + row) < total; ++row)
    {
        const auto* e = fb.VisibleEntryAt(top + row);
        if (e == nullptr)
        {
            continue;
        }
        std::array<char, 24U> meta{};
        foundation::BufferWriter mw{meta};
        if (e->selected)
        {
            mw.write("* ");
        }
        (e->kind == FileKind::Directory) ? mw.write("<DIR>")
        : (e->kind == FileKind::Device)  ? mw.write("<DEV>")
                                         : mw.write_u64(e->sizeBytes).write("B");
        (void)sc.labels[row].assign(mw.view());
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 31, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(r);
        rn.icon = (e->kind == FileKind::Directory) ? E72IconId::Folder : E72IconId::Files;
        rn.iconSize = E72IconSize::S16;
        rn.font = E72FontFace::Title16;
        rn.i0 = 1;
        rn.i1 = 1;
        rn.flags |= ((top + row) == sel) ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
        b.SetTexts(r, e->name.view(), sc.labels[row].view());
    }
    if (total > 4U)
    {
        auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 70, 6, 124));
        sn.i0 = 4;
        sn.i1 = static_cast<std::int32_t>(total);
        sn.i2 = static_cast<std::int32_t>(top);
    }
    AddActionStrip(b, body, {"s:Sort", "c:Copy", "n:Mkdir", "d:Del"});
}

void BuildFilesInfo(const DesktopShell& shell, const FileBrowserModel& fb, UiBuilder& b,
                    NodeId body) noexcept
{
    auto& sc = SharedScratch();
    AddTabStrip(b, body, {"Browse", "Info", "Clip"}, 1U);
    const NodeId panel = MakePanel(b, body, 2U, 2U);
    const std::size_t total = fb.VisibleCount();
    const auto* e =
        (total > 0U) ? fb.VisibleEntryAt(std::min(shell.ActiveCursor(), total - 1U)) : nullptr;
    std::array<char, 24U> szBuf{};
    std::array<char, 16U> selBuf{};
    foundation::BufferWriter{szBuf}.write_u64(e != nullptr ? e->sizeBytes : 0U).write(" B");
    foundation::BufferWriter{selBuf}.write_u64(fb.SelectedCount());
    (void)sc.labels[0U].assign(szBuf.data());
    (void)sc.labels[1U].assign(selBuf.data());
    AddInfoRow(b, panel, "Name", e != nullptr ? e->name.view() : "(empty)", true);
    AddInfoRow(b, panel, "Path", e != nullptr ? e->path.view() : fb.CurrentPath());
    AddInfoRow(b, panel, "Kind",
               e != nullptr ? kKindNames[static_cast<std::size_t>(e->kind) % 3U] : "-");
    AddInfoRow(b, panel, "Size", sc.labels[0U].view());
    AddInfoRow(b, panel, "Selected", sc.labels[1U].view());
    AddInfoRow(b, panel, "Clipboard",
               kClipNames[static_cast<std::size_t>(fb.ActiveClipboardOp()) % 3U]);
}

void BuildFilesClip(const FileBrowserModel& fb, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Browse", "Info", "Clip"}, 2U);
    const NodeId panel = MakePanel(b, body, 2U, 2U);
    const ClipboardOp op = fb.ActiveClipboardOp();
    AddInfoRow(b, panel, "Op", kClipNames[static_cast<std::size_t>(op) % 3U], true);
    AddInfoRow(b, panel, "Source", op != ClipboardOp::None ? fb.ClipboardSourcePath() : "(empty)");
    AddInfoRow(b, panel, "Target", fb.CurrentPath());
    AddInfoRow(b, panel, "Paste", op != ClipboardOp::None ? "Enter to paste" : "Press c or x");
    AddActionStrip(b, body, {"c:Copy", "x:Move", "v:Paste", "Tab:Back"});
}

void BuildProfilesList(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const auto active = shell.Profiles().ActiveProfile();
    const bool timed = shell.Profiles().IsTimedOverrideActive();
    const std::uint64_t remSec = shell.Profiles().RemainingOverrideMs(shell.LastNowMs()) / 1000ULL;
    const NodeId list = MakePanel(b, body, 4U, 3U, 1U);
    for (std::size_t i = 0U; i < profiles::ProfileSwitcherModel::kProfileCount; ++i)
    {
        const auto id = static_cast<profiles::ProfileId>(i);
        const auto& pol = profiles::ProfileSwitcherModel::PolicyFor(id);
        std::string_view badge = (id == active) ? (shell.IsRussian() ? "АКТИВЕН" : "ACTIVE")
                                                : (pol.loraRxEnabled ? "RF ON" : "RF OFF");
        if (id == active && timed)
        {
            std::array<char, 24U> tb{};
            foundation::BufferWriter tw{tb};
            tw.write("SIL ").write_u64(remSec / 60ULL);
            tw.write((remSec % 60ULL) < 10ULL ? ":0" : ":").write_u64(remSec % 60ULL);
            (void)sc.labels[i].assign(tw.view());
            badge = sc.labels[i].view();
        }
        const NodeId row = b.AddNode(list, UiNodeKind::SettingRow, 32, UiSizeMode::Fixed);
        b.Tree().Node(row).flags |=
            static_cast<std::uint8_t>(kFlagDarkBg) |
            ((i == shell.ActiveCursor()) ? static_cast<std::uint8_t>(kFlagSelected) : 0U);
        b.SetTexts(row, shell.IsRussian() ? pol.nameRu : pol.nameEn, badge);
    }
}

void BuildProfilesPolicy(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const auto& pol = shell.Profiles().ActivePolicy();
    const NodeId panel = MakePanel(b, body, 2U, 2U);
    std::array<char, 24U> pwr{};
    foundation::BufferWriter pw{pwr};
    pw.write("BL ").write_u64(pol.backlightPercent).write("% / ");
    pw.write_u64(pol.syncIntervalMinutes).write("m");
    (void)sc.labels[0U].assign(pw.view());
    AddInfoRow(b, panel, "Profile", shell.IsRussian() ? pol.nameRu : pol.nameEn, true);
    AddInfoRow(b, panel, "LoRa RX", pol.loraRxEnabled ? "ON" : "OFF");
    AddInfoRow(b, panel, "LoRa TX", pol.loraTxEnabled ? "ON" : "OFF");
    AddInfoRow(b, panel, "Wi-Fi Sync", pol.wifiAutoSyncEnabled ? "AUTO" : "OFF");
    AddInfoRow(b, panel, "Audio", pol.audioAlertsEnabled ? "ON" : "MUTED");
    AddInfoRow(b, panel, "Power", sc.labels[0U].view());
}

void BuildProfilesSystem(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const NodeId panel = MakePanel(b, body, 2U, 2U);
    AddInfoRow(b, panel, "MCU", "ESP32-S3 240MHz");
    AddInfoRow(b, panel, "LCD", "320x240 RGB565");
    AddInfoRow(b, panel, "RAM", "Static Pools");
    AddInfoRow(b, panel, "Theme", kThemeNames[static_cast<std::size_t>(shell.E72Theme()) % 3U]);
    AddInfoRow(b, panel, "Locale", shell.IsRussian() ? "RU" : "EN");
    AddInfoRow(b, panel, "Effects", shell.ThemeEffectsEnabled() ? "ON" : "OFF");
    AddActionStrip(b, body, {"Fastboot", "Recovery"},
                   static_cast<std::int8_t>(shell.ActiveCursor() % 2U));
}

void HandleFileCharCmd(DesktopShell& shell, FileBrowserModel& fb, char ch) noexcept
{
    const std::size_t total = fb.VisibleCount();
    const auto* e =
        (total > 0U) ? fb.VisibleEntryAt(std::min(shell.ActiveCursor(), total - 1U)) : nullptr;
    (ch == 's')                   ? fb.SetSortMode(static_cast<SortMode>(
                      (static_cast<std::uint8_t>(fb.CurrentSortMode()) + 1U) % 4U))
    : (ch == 'c' && e != nullptr) ? static_cast<void>(fb.StageCopy(e->path.view()))
    : (ch == 'x' && e != nullptr) ? static_cast<void>(fb.StageMove(e->path.view()))
    : (ch == 'v')                 ? static_cast<void>(fb.PasteIntoCurrent())
    : (ch == 'n')                 ? static_cast<void>(fb.CreateDirectory("new_dir"))
    : (ch == 'd' && e != nullptr) ? static_cast<void>(fb.DeleteEntry(e->path.view()))
    : (ch == ' ' && e != nullptr) ? static_cast<void>(fb.ToggleSelection(e->path.view()))
                                  : static_cast<void>(0);
    const std::size_t after = fb.VisibleCount();
    shell.SetActiveCursor((after == 0U) ? 0U : std::min(shell.ActiveCursor(), after - 1U));
}

} // namespace

void InitFilesView(DesktopShell& shell, std::uint64_t) noexcept
{
    (void)shell.EmplaceActiveState<FilesViewState>();
}

void HandleFilesInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = shell.ActiveStateAs<FilesViewState>();
    if (st == nullptr)
    {
        return;
    }
    auto& fb = st->model;
    const auto* e = fb.VisibleEntryAt(shell.ActiveCursor());
    switch (ev.key)
    {
    case ShellKey::Tab:
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % 3U);
        break;
    case ShellKey::Back:
        (st->tab != 0U) ? static_cast<void>(st->tab = 0U)
        : (fb.CurrentPath() == "/")
            ? shell.ReturnHome()
            : static_cast<void>(((void)fb.NavigateUp(), shell.SetActiveCursor(0U)));
        break;
    case ShellKey::Enter:
        (st->tab == 2U) ? static_cast<void>(((void)fb.PasteIntoCurrent(), st->tab = 0U,
                                             shell.SetActiveCursor(0U)))
        : (st->tab == 0U && e != nullptr && e->kind == FileKind::Directory)
            ? static_cast<void>(((void)fb.NavigateTo(e->path.view()), shell.SetActiveCursor(0U)))
            : static_cast<void>(0);
        break;
    case ShellKey::Char:
        HandleFileCharCmd(shell, fb, ev.ascii);
        break;
    default:
        if (st->tab == 0U)
        {
            StepCursor(shell, ev.key, fb.VisibleCount());
        }
        break;
    }
}

void BuildFilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<FilesViewState>();
    const std::uint8_t tab = (st != nullptr) ? static_cast<std::uint8_t>(st->tab % 3U) : 0U;
    (st == nullptr) ? AddTabStrip(b, body, {"Browse", "Info", "Clip"}, 0U)
    : (tab == 1U)   ? BuildFilesInfo(shell, st->model, b, body)
    : (tab == 2U)   ? BuildFilesClip(st->model, b, body)
                    : BuildFilesBrowse(shell, st->model, b, body);
}

void HandleProfilesInput(DesktopShell& shell, const ShellInputEvent& ev,
                         std::uint64_t nowMs) noexcept
{
    const bool isSys = (ev.key == ShellKey::Char && (ev.ascii == 'f' || ev.ascii == 'r'));
    (ev.key == ShellKey::Back) ? shell.ReturnHome()
    : (ev.key == ShellKey::Tab)
        ? static_cast<void>((
              [&]() noexcept
              {
                  const auto n = static_cast<std::uint8_t>((shell.ActiveSubTab() + 1U) % 3U);
                  shell.SetActiveSubTab(n);
                  shell.SetActiveCursor(
                      (n == 0U) ? static_cast<std::size_t>(shell.Profiles().ActiveProfile()) : 0U);
              })())
    : (shell.ActiveSubTab() % 3U == 0U)
        ? ((ev.key == ShellKey::Enter) ? shell.MutableProfiles().SetProfile(
                                             static_cast<profiles::ProfileId>(shell.ActiveCursor()))
           : (ev.key == ShellKey::Char && ev.ascii == 't')
               ? static_cast<void>(
                     shell.MutableProfiles().ActivateTimedSilent(nowMs, 30ULL * 60ULL * 1000ULL))
               : StepCursor(shell, ev.key, profiles::ProfileSwitcherModel::kProfileCount))
    : (shell.ActiveSubTab() % 3U == 2U)
        ? ((ev.key == ShellKey::Enter || isSys)
               ? shell.RequestSystemAction(
                     ((ev.key == ShellKey::Enter && shell.ActiveCursor() % 2U == 0U) ||
                      ev.ascii == 'f')
                         ? SystemAction::RebootFastboot
                         : SystemAction::RebootRecovery)
               : StepCursor(shell, ev.key, 2U))
        : static_cast<void>(0);
}

void BuildProfilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const std::uint8_t subTab = static_cast<std::uint8_t>(shell.ActiveSubTab() % 3U);
    AddTabStrip(b, body, {"Profiles", "Policy", "System"}, subTab);
    (subTab == 1U) ? BuildProfilesPolicy(shell, b, body)
                   : ((subTab == 2U) ? BuildProfilesSystem(shell, b, body)
                                     : BuildProfilesList(shell, b, body));
}

void BuildTerminalNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* term = shell.ActiveStateAs<terminal::Vt100TerminalCore>();
    auto& sc = SharedScratch();
    AddTabStrip(b, body, {"Local", "SSH", "Serial"},
                (term != nullptr) ? static_cast<std::uint8_t>(term->GetActiveTab()) % 3U : 0U);
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    if (term != nullptr && pane != kInvalidNode)
    {
        const std::size_t off = term->GetScrollOffset();
        const std::size_t usable =
            std::min<std::size_t>(term->GetTotalLines(), terminal::Vt100TerminalCore::kRows);
        const std::size_t rows = (usable > off) ? std::min<std::size_t>(usable - off, 10U) : 0U;
        for (std::size_t r = 0U; r < rows; ++r)
        {
            std::array<char, 52U> buf{};
            std::size_t len = 0U;
            for (std::size_t c = 0U; c < terminal::Vt100TerminalCore::kColumns; ++c)
            {
                const auto cell = term->GetCell(off + (rows - 1U - r), c);
                const char32_t g = cell.has_value() ? cell.value().GetGlyph() : U' ';
                buf[c] = (g >= 32U && g <= 126U) ? static_cast<char>(g) : ' ';
                len = (buf[c] != ' ') ? (c + 1U) : len;
            }
            (void)sc.lines[r].assign({buf.data(), len});
            sc.lineViews[r] = sc.lines[r].view();
        }
        auto& pn = b.Tree().Node(pane);
        pn.userData = sc.lineViews.data();
        pn.i0 = static_cast<std::int32_t>(rows);
        pn.i1 = 1;
    }
    AddActionStrip(b, body, {"Tab:Ch", "Up/Dn:Scr", "Enter:NL"});
}

} // namespace gbx::apps::desktop_shell::views
