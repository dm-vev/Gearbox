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

std::array<foundation::StaticString<24U>, 6U> g_fileMeta{};
std::array<foundation::StaticString<54U>, 10U> g_termScratch{};
std::array<std::string_view, 10U> g_termLines{};

} // namespace

void BuildFilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* fb = shell.ActiveStateAs<file_manager::FileBrowserModel>();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 26, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Folder;
        b.SetTexts(hdr, fb != nullptr ? fb->CurrentPath() : "/",
                   shell.IsRussian() ? "Файлы" : "SD/VFS");
    }
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    if (fb == nullptr)
    {
        return;
    }
    const std::size_t total = fb->VisibleCount();
    const std::size_t sel = std::min(shell.ActiveCursor(), total > 0U ? total - 1U : 0U);
    const std::size_t top = (sel >= 5U) ? (sel - 4U) : 0U;
    for (std::size_t row = 0U; row < 5U && (top + row) < total; ++row)
    {
        const auto* e = fb->VisibleEntryAt(top + row);
        if (e == nullptr)
        {
            continue;
        }
        std::array<char, 20U> meta{};
        foundation::BufferWriter mw{meta};
        (e->kind == file_manager::FileKind::Directory)
            ? mw.write("<DIR>")
            : (e->kind == file_manager::FileKind::Device ? mw.write("<DEV>")
                                                         : mw.write_u64(e->sizeBytes).write("B"));
        (void)g_fileMeta[row].assign(mw.view());
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 32, UiSizeMode::Fixed);
        if (r != kInvalidNode)
        {
            auto& rn = b.Tree().Node(r);
            rn.icon = (e->kind == file_manager::FileKind::Directory) ? E72IconId::Folder
                                                                     : E72IconId::Files;
            rn.iconSize = E72IconSize::S16;
            rn.font = E72FontFace::Title16;
            rn.i0 = 1;
            rn.i1 = 1;
            if ((top + row) == sel)
            {
                rn.flags |= kFlagSelected;
            }
            b.SetTexts(r, e->name.view(), g_fileMeta[row].view());
        }
    }
    if (total > 5U)
    {
        const NodeId sb = b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 52, 6, 160);
        if (sb != kInvalidNode)
        {
            auto& sn = b.Tree().Node(sb);
            sn.i0 = 5;
            sn.i1 = static_cast<std::int32_t>(total);
            sn.i2 = static_cast<std::int32_t>(top);
        }
    }
}

void BuildProfilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto active = shell.Profiles().ActiveProfile();
    const NodeId paper = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    b.Tree().Node(paper).padX = 4;
    b.Tree().Node(paper).padY = 4;
    b.Tree().Node(paper).gap = 2;
    for (std::size_t i = 0U; i < profiles::ProfileSwitcherModel::kProfileCount; ++i)
    {
        const auto id = static_cast<profiles::ProfileId>(i);
        const auto& pol = profiles::ProfileSwitcherModel::PolicyFor(id);
        const std::string_view badge = (id == active) ? (shell.IsRussian() ? "АКТИВЕН" : "ACTIVE")
                                                      : (pol.loraRxEnabled ? "RF ON" : "RF OFF");
        const NodeId row = b.AddNode(paper, UiNodeKind::SettingRow, 36, UiSizeMode::Fixed);
        if (row != kInvalidNode)
        {
            if (i == shell.ActiveCursor())
            {
                b.Tree().Node(row).flags |= kFlagSelected;
            }
            b.Tree().Node(row).flags |= kFlagDarkBg;
            b.SetTexts(row, shell.IsRussian() ? pol.nameRu : pol.nameEn, badge);
        }
    }
}

void BuildTerminalNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* term = shell.ActiveStateAs<terminal::Vt100TerminalCore>();
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    if (hdr != kInvalidNode)
    {
        b.Tree().Node(hdr).icon = E72IconId::Terminal;
        b.SetTexts(hdr, "VT100 Terminal", "ANSI");
    }
    const NodeId pane = b.AddNode(body, UiNodeKind::TerminalPane, 0, UiSizeMode::Fill);
    if (term == nullptr || pane == kInvalidNode)
    {
        return;
    }
    const std::size_t rows = std::min<std::size_t>(term->GetTotalLines(), 10U);
    for (std::size_t r = 0U; r < rows; ++r)
    {
        const std::size_t back = rows - 1U - r;
        std::array<char, 52U> buf{};
        std::size_t len = 0U;
        const std::size_t maxCols =
            std::min<std::size_t>(terminal::Vt100TerminalCore::kColumns, buf.size());
        for (std::size_t c = 0U; c < maxCols; ++c)
        {
            const auto cell = term->GetCell(back, c);
            const char32_t g = cell.has_value() ? cell.value().GetGlyph() : U' ';
            buf[c] = (g >= 32U && g <= 126U) ? static_cast<char>(g) : ' ';
            if (buf[c] != ' ')
            {
                len = c + 1U;
            }
        }
        (void)g_termScratch[r].assign({buf.data(), len});
        g_termLines[r] = g_termScratch[r].view();
    }
    auto& pn = b.Tree().Node(pane);
    pn.userData = g_termLines.data();
    pn.i0 = static_cast<std::int32_t>(rows);
}

} // namespace gbx::apps::desktop_shell::views
