// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellFileState.hpp"
#include "gbx/Api/Graphics/E72Renderer.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>
namespace gbx::apps::desktop_shell::views
{
void LoadFilePreviewLines(DesktopShell&, std::span<foundation::StaticString<46U>>,
                          std::size_t&) noexcept;
namespace
{
using namespace api::user_interface::tree;
using seeds::FileRowItem;
using seeds::kFileOptions;
constexpr auto& kDrives = seeds::kFileDrives;

void BuildDirectoryBrowser(const DesktopShell& shell, const FilesViewState& st, UiBuilder& b,
                           NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const std::size_t total = st.itemCount,
                      sel = total ? std::min(shell.ActiveCursor(), total - 1U) : 0U;
    const std::size_t kVisible = 5U - st.renaming - !st.notice.empty();
    const std::size_t top = (sel >= kVisible) ? (sel - kVisible + 1U) : 0U;
    const NodeId fg = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    std::array<char, 20U> cntBuf{};
    (void)sc.labels[7U].assign(foundation::BufferWriter{cntBuf}
                                   .write("< ")
                                   .write_u64(total ? (sel + 1U) : 0U)
                                   .write("/")
                                   .write_u64(total)
                                   .write(" >")
                                   .view());
    const NodeId hdr = b.AddNode(fg, UiNodeKind::HStack, 22, UiSizeMode::Fixed);
    b.Tree().Node(hdr).padX = 6;
    const auto* vfs = LiveFiles(shell);
    const NodeId pl = b.AddNode(hdr, UiNodeKind::Label, 20, UiSizeMode::Fixed),
                 cl = b.AddNode(hdr, UiNodeKind::Label, 20, UiSizeMode::Fixed);
    b.Tree().Node(pl).font = E72FontFace::Bold14,
    b.SetTexts(pl, vfs ? vfs->CurrentPath() : kDrives[st.driveIdx % kDrives.size()].path);
    auto& cn = b.Tree().Node(cl);
    cn.wMode = UiSizeMode::Fixed, cn.fixedW = 78, cn.font = E72FontFace::Title16,
    cn.align = E72TextAlign::End, b.SetTexts(cl, sc.labels[7U].view());
    if (!total)
    {
        const NodeId empty = b.AddNode(fg, UiNodeKind::Label, 40, UiSizeMode::Fixed);
        b.Tree().Node(empty).align = E72TextAlign::Center;
        return b.SetTexts(empty, shell.Tr("Empty folder", "Папка пуста"));
    }
    const NodeId list = b.AddNode(fg, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    for (std::size_t row = 0U; row < kVisible && (top + row) < total; ++row)
    {
        const auto& item = st.items[top + row];
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 32, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(r);
        if (top + row == sel)
            rn.flags |= kFlagSelected;
        rn.icon = item.isDir ? E72IconId::Folder : E72IconId::Files, rn.iconSize = E72IconSize::S24,
        rn.font = E72FontFace::Title16, rn.i0 = 1, rn.i1 = 1;
        b.SetTexts(r, item.name.view(), item.sizeDate.view());
    }
    st.renaming
        ? AddSymbianInput(b, body, {st.renameBuf.data(), st.renameLen}, "Rename to...", true)
        : void();
    (total > kVisible) ? AddAppScrollbar(b, body, 46, static_cast<std::int16_t>(32 * kVisible),
                                         kVisible, total, top)
                       : void();
}

void BuildFilePreview(const DesktopShell& shell, const FilesViewState& st, UiBuilder& b,
                      NodeId body) noexcept
{
    const FileRowItem* it =
        st.itemCount ? &st.items[std::min(shell.ActiveCursor(), st.itemCount - 1U)] : nullptr;
    const auto* vfs = LiveFiles(shell);
    app_seeds::BuildFilesPreviewView(b, body, it ? it->sizeOnly : "0 B", it ? it->modified : "--",
                                     it ? it->typeLabel : "Unknown",
                                     vfs ? vfs->CurrentPath()
                                         : kDrives[st.driveIdx % kDrives.size()].path,
                                     st.preview, st.previewCount);
}

void OpenFile(DesktopShell& shell, FilesViewState& st, bool details) noexcept
{
    if (!st.itemCount)
    {
        st.notice = "No file selected";
        return;
    }
    auto* vfs = st.binding;
    if (vfs && !details && st.items[shell.ActiveCursor()].isDir)
    {
        if (vfs->OpenSelected())
            return SyncFromLiveVfs(shell, st);
        st.notice = "Cannot read directory";
        return;
    }
    st.tab = 2U;
    LoadFilePreviewLines(shell, st.preview, st.previewCount);
}

void ApplyFilePopupAction(DesktopShell& shell, FilesViewState& st) noexcept
{
    const auto act = st.popupCursor;
    st.popupOpen = false;
    st.tab = 1U;
    auto* vfs = st.binding;
    const auto idx = shell.ActiveCursor();
    if (act != 2U && idx >= st.itemCount)
    {
        st.notice = "No file selected";
        return;
    }
    switch (act)
    {
    case 0U:
    case 6U:
        return OpenFile(shell, st, act == 6U);
    case 1U:
    case 3U:
    {
        const auto op =
            act == 1U ? file_manager::ClipboardOp::Copy : file_manager::ClipboardOp::Move;
        if (!vfs || !vfs->StageSelected(op))
            st.notice = act == 1U ? "Copy failed" : "Move failed";
        return;
    }
    case 2U:
    {
        std::array<std::uint8_t, 512U> scratch{};
        if (vfs)
            return FinishFileChange(shell, st, vfs->PasteIntoCurrent(scratch), "Paste failed");
        st.notice = "Paste failed";
        return;
    }
    case 4U:
    {
        if (st.items[idx].isDir)
        {
            st.notice = "Cannot rename directory";
            return;
        }
        const auto name = st.items[idx].name.view();
        st.renameLen = std::min(name.size(), st.renameBuf.size() - 1U);
        std::copy_n(name.data(), st.renameLen, st.renameBuf.data());
        st.renameBuf[st.renameLen] = '\0';
        st.renaming = true;
        return;
    }
    case 5U:
        if (vfs)
            return FinishFileChange(shell, st, vfs->DeleteSelected(), "Delete failed");
        std::copy(st.items.begin() + static_cast<std::ptrdiff_t>(idx + 1U),
                  st.items.begin() + static_cast<std::ptrdiff_t>(st.itemCount),
                  st.items.begin() + static_cast<std::ptrdiff_t>(idx));
        --st.itemCount;
        shell.SetActiveCursor(st.itemCount ? std::min(idx, st.itemCount - 1U) : 0U);
    }
}

void HandleFilePopupKey(DesktopShell& shell, FilesViewState& st, const ShellInputEvent& ev) noexcept
{
    const std::size_t n = kFileOptions.size();
    (ev.key == ShellKey::Back || ev.key == ShellKey::Menu) ? static_cast<void>(st.popupOpen = false)
    : (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        ? static_cast<void>(st.popupCursor = static_cast<std::uint8_t>(
                                (st.popupCursor + ((ev.key == ShellKey::Up) ? (n - 1U) : 1U)) % n))
    : (ev.key == ShellKey::Enter) ? ApplyFilePopupAction(shell, st)
                                  : static_cast<void>(0);
}
void HandleRenameInput(DesktopShell& shell, FilesViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Back)
    {
        return static_cast<void>(st.renaming = false);
    }
    if (ev.key != ShellKey::Enter)
    {
        return static_cast<void>(
            EditLineInput(st.renameBuf.data(), st.renameBuf.size(), st.renameLen, ev));
    }
    if (!st.renameLen)
    {
        st.notice = "Name required";
        return;
    }
    const std::string_view name{st.renameBuf.data(), st.renameLen};
    if (st.binding)
    {
        const auto result = st.binding->RenameSelected(name);
        FinishFileChange(shell, st, result, "Rename failed");
        if (!result && st.itemCount)
            return;
    }
    else
        (void)st.items[shell.ActiveCursor()].name.assign(name);
    st.renaming = false;
}
} // namespace

void InitFilesView(DesktopShell& shell, std::uint64_t) noexcept
{
    auto& st = *shell.EmplaceActiveState<FilesViewState>();
    st.binding = LiveFiles(shell);
    shell.SetActiveCursor(st.driveIdx);
    if (!shell.LiveContext())
        return SeedDefaultDirectory(st);
    if (!st.binding)
        return;
    if (st.binding->NavigateTo("/sd"))
        return SyncFromLiveVfs(shell, st);
    st.driveIdx = 0U;
    if (st.binding->NavigateTo("/flash"))
    {
        st.notice = "SD unavailable";
        return SyncFromLiveVfs(shell, st);
    }
    shell.SetActiveCursor(0);
    st.notice = "Cannot read directory";
}

void HandleFilesInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t now) noexcept
{
    auto* st = shell.ActiveStateAs<FilesViewState>();
    auto* vfs = LiveFiles(shell);
    if (!st || st->binding != vfs)
        return InitFilesView(shell, now);
    if (shell.LiveContext() && !vfs)
    {
        if (ev.key == ShellKey::Back)
            shell.ReturnHome();
        return;
    }
    st->notice = {};
    if (st->tab == 0)
    {
        if (ev.key == ShellKey::Back)
            return shell.ReturnHome();
        if (ev.key != ShellKey::Enter && ev.key != ShellKey::Tab && ev.key != ShellKey::Menu)
            return StepCursor(shell, ev.key, kDrives.size());
        st->driveIdx = static_cast<std::uint8_t>(shell.ActiveCursor() % kDrives.size());
        if (vfs)
        {
            if (vfs->NavigateTo(kDrives[st->driveIdx].path))
                return SyncFromLiveVfs(shell, *st);
            st->notice = "Cannot read directory";
            return;
        }
        st->tab = 1;
        return shell.SetActiveCursor(st->itemCount > 3U ? 3U : 0U);
    }
    // Direct row activation (including touch) must target the highlighted entry.
    const auto idx = st->itemCount ? std::min(shell.ActiveCursor(), st->itemCount - 1U) : 0U;
    shell.SetActiveCursor(idx);
    if (vfs)
        vfs->MoveCursor(static_cast<int>(idx) - static_cast<int>(vfs->CursorIndex()));
    if (st->renaming || st->popupOpen)
        return st->renaming ? HandleRenameInput(shell, *st, ev)
                            : HandleFilePopupKey(shell, *st, ev);
    if (ev.key == ShellKey::Menu || (ev.key == ShellKey::Char && ev.ascii == 'o'))
    {
        st->popupOpen = true;
        st->popupCursor = 0U;
    }
    else if ((ev.key == ShellKey::Tab && st->tab == 2) ||
             (ev.key == ShellKey::Back && st->tab == 1))
    {
        if (st->tab == 1 && vfs && vfs->CurrentPath() != "/sd" && vfs->CurrentPath() != "/flash" &&
            vfs->CurrentPath() != "/")
        {
            if (vfs->NavigateUp())
                return SyncFromLiveVfs(shell, *st);
            st->notice = "Cannot read directory";
            return;
        }
        st->tab = 0;
        shell.SetActiveCursor(st->driveIdx);
    }
    else if (ev.key == ShellKey::Back)
        st->tab = 1;
    else if (st->tab == 1 && (ev.key == ShellKey::Enter || ev.key == ShellKey::Tab))
        OpenFile(shell, *st, ev.key == ShellKey::Tab);
    else if (st->tab == 1)
    {
        StepCursor(shell, ev.key, st->itemCount);
        if (vfs)
            vfs->MoveCursor(static_cast<int>(shell.ActiveCursor()) - static_cast<int>(idx));
    }
}
void BuildFilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<FilesViewState>();
    if (!st)
    {
        return AddTabStrip(b, body, {"Roots", "Browse", "Info"}, 0U);
    }
    if ((shell.LiveContext() && !LiveFiles(shell)) || st->binding != LiveFiles(shell))
    {
        AddInfoRow(b, body, "Files unavailable", {});
        return app_seeds::BuildFilesRootsView(shell, b, body);
    }
    if (!st->notice.empty())
        AddInfoRow(b, body, st->notice, {});
    const auto tab = static_cast<std::uint8_t>(st->tab % 3U);
    (tab == 0U)   ? app_seeds::BuildFilesRootsView(shell, b, body)
    : (tab == 2U) ? BuildFilePreview(shell, *st, b, body)
                  : BuildDirectoryBrowser(shell, *st, b, body);
    st->popupOpen ? AddPopupOverlay(b, body, kFileOptions, st->popupCursor, 4, 160) : void();
}
} // namespace gbx::apps::desktop_shell::views
