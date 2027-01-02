/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellSystemViews.cpp
 * System desktop shell views for File Manager and VT100 Terminal.
 */
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"
#include "gbx/Applications/FileManager/FileBrowserModel.hpp"
#include "gbx/Applications/SecurityVault/TotpVaultPersistence.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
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
using seeds::kDefaultFiles;
using seeds::kFileOptions;
constexpr auto& kDrives = seeds::kFileDrives;

struct FilesViewState
{
    file_manager::FileBrowserModel model{};
    std::array<FileRowItem, 8U> items{};
    std::array<foundation::StaticString<46U>, 4U> preview{};
    std::array<char, 32U> renameBuf{};
    std::size_t itemCount{0U}, previewCount{0U}, renameLen{0U};
    std::uint16_t flashCount{0U}, sdCount{0U};
    std::uint8_t tab{0U}, driveIdx{1U}, popupCursor{0U};
    bool popupOpen{false}, renaming{false}, liveMode{false}, flashMounted{false}, sdMounted{false};
};

file_manager::FileBrowserLiveVfs* LiveFiles(DesktopShell& sh) noexcept
{
    return (sh.LiveContext() != nullptr) ? sh.LiveContext()->files : nullptr;
}
void LoadSelectedPreview(DesktopShell& shell, FilesViewState& st) noexcept
{
    LoadFilePreviewLines(shell, st.preview, st.previewCount);
}
void SyncFromLiveVfs(file_manager::FileBrowserLiveVfs& vfs, FilesViewState& st) noexcept
{
    st.itemCount = 0U;
    const std::size_t n = std::min<std::size_t>(vfs.EntryCount(), st.items.size());
    for (std::size_t i = 0U; i < n; ++i)
    {
        const auto* e = vfs.EntryAt(i);
        if (!e)
        {
            continue;
        }
        auto& slot = st.items[st.itemCount++];
        slot.isDir = (e->kind == file_manager::FileKind::Directory), slot.modified = "VFS";
        (void)slot.name.assign(e->name.view());
        if (slot.isDir)
        {
            (void)slot.name.append("/"), (void)slot.sizeDate.assign("DIR"),
                slot.sizeOnly = "--", slot.typeLabel = "Folder";
        }
        else
        {
            std::array<char, 20U> sb{};
            (void)slot.sizeDate.assign(foundation::BufferWriter{sb}
                                           .write_u64((e->sizeBytes + 1023U) / 1024U)
                                           .write(" KB")
                                           .view());
            slot.sizeOnly = slot.sizeDate.view(), slot.typeLabel = "File";
        }
    }
}

void SeedDefaultDirectory(FilesViewState& st) noexcept
{
    st.itemCount = 0U;
    for (const auto& s : kDefaultFiles)
    {
        auto& slot = st.items[st.itemCount++];
        (void)slot.name.assign(s.name), (void)slot.sizeDate.assign(s.sizeDate);
        slot.sizeOnly = s.sizeOnly, slot.modified = s.modified, slot.typeLabel = s.typeLabel;
        slot.isDir = s.isDir;
    }
}

void BuildStorageRoots(const DesktopShell& shell, const FilesViewState& st, UiBuilder& b,
                       NodeId body) noexcept
{
    app_seeds::BuildFilesRootsView(shell, b, body, st.liveMode, st.flashMounted, st.flashCount,
                                   st.sdMounted, st.sdCount);
}

void BuildDirectoryBrowser(const DesktopShell& shell, const FilesViewState& st, UiBuilder& b,
                           NodeId body) noexcept
{
    auto& sc = SharedScratch();
    AddTabStrip(b, body, {"Roots", "Browse", "Info"}, 1U);
    const std::size_t total = st.itemCount,
                      sel = total ? std::min(shell.ActiveCursor(), total - 1U) : 0U;
    std::array<char, 16U> cntBuf{};
    (void)sc.labels[7U].assign(foundation::BufferWriter{cntBuf}
                                   .write_u64(total ? (sel + 1U) : 0U)
                                   .write("/")
                                   .write_u64(total)
                                   .view());
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    b.Tree().Node(hdr).icon = E72IconId::Folder;
    const auto* vfs = shell.LiveContext() ? shell.LiveContext()->files : nullptr;
    b.SetTexts(hdr, vfs ? vfs->CurrentPath() : kDrives[st.driveIdx % kDrives.size()].path,
               sc.labels[7U].view());
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    constexpr std::size_t kVisible = 5U;
    const std::size_t top = (sel >= kVisible) ? (sel - kVisible + 1U) : 0U;
    for (std::size_t row = 0U; row < kVisible && (top + row) < total; ++row)
    {
        const auto& item = st.items[top + row];
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 29, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(r);
        rn.icon = item.isDir ? E72IconId::Folder : E72IconId::Files, rn.iconSize = E72IconSize::S24,
        rn.font = E72FontFace::Title16, rn.i0 = 1, rn.i1 = 1,
        rn.flags |= ((top + row) == sel) ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
        b.SetTexts(r, item.name.view(), item.sizeDate.view());
    }
    st.renaming
        ? AddSymbianInput(b, body, {st.renameBuf.data(), st.renameLen}, "Rename to...", true)
        : void();
    (total > kVisible) ? AddAppScrollbar(b, body, 72, 140, kVisible, total, top) : void();
}

void BuildFilePreview(const DesktopShell& shell, const FilesViewState& st, UiBuilder& b,
                      NodeId body) noexcept
{
    const std::size_t idx =
        (st.itemCount > 0U) ? std::min(shell.ActiveCursor(), st.itemCount - 1U) : 0U;
    const FileRowItem* item = (st.itemCount > 0U) ? &st.items[idx] : nullptr;
    const auto* vfs = (shell.LiveContext() != nullptr) ? shell.LiveContext()->files : nullptr;
    app_seeds::BuildFilesPreviewView(
        b, body, item ? item->sizeOnly : "0 B", item ? item->modified : "--",
        item ? item->typeLabel : "Unknown",
        vfs ? vfs->CurrentPath() : kDrives[st.driveIdx % kDrives.size()].path, st.preview,
        st.previewCount);
}

void ApplyFilePopupAction(DesktopShell& shell, FilesViewState& st) noexcept
{
    const auto act = static_cast<std::uint8_t>(st.popupCursor % kFileOptions.size());
    st.popupOpen = false;
    const std::size_t idx = st.itemCount ? std::min(shell.ActiveCursor(), st.itemCount - 1U) : 0U;
    auto* vfs = LiveFiles(shell);
    if (act == 0U || act == 6U)
    {
        if (vfs && act == 0U && vfs->EntryCount() && st.itemCount && st.items[idx].isDir &&
            vfs->OpenSelected().has_value())
        {
            return SyncFromLiveVfs(*vfs, st), shell.SetActiveCursor(0U);
        }
        st.tab = (st.tab == 0U) ? 1U : 2U;
        if (st.tab == 2U)
        {
            LoadSelectedPreview(shell, st);
        }
    }
    else if (act == 1U || act == 3U)
    {
        const auto op =
            (act == 1U) ? file_manager::ClipboardOp::Copy : file_manager::ClipboardOp::Move;
        (vfs && vfs->EntryCount())
            ? static_cast<void>(vfs->StageSelected(op))
            : static_cast<void>(act == 1U ? st.model.StageCopy("/sd/README.md")
                                          : st.model.StageMove("/sd/README.md"));
    }
    else if (act == 2U && vfs)
    {
        std::array<std::uint8_t, 512U> scratch{};
        if (vfs->PasteIntoCurrent(scratch).is_ok())
        {
            SyncFromLiveVfs(*vfs, st);
        }
    }
    else if (act == 4U && st.itemCount && !st.items[idx].isDir)
    {
        const std::string_view nm = st.items[idx].name.view();
        st.renameLen = std::min(nm.size(), st.renameBuf.size() - 1U);
        std::copy_n(nm.data(), st.renameLen, st.renameBuf.data());
        st.renameBuf[st.renameLen] = '\0';
        st.renaming = true;
    }
    else if (act == 5U && st.itemCount && vfs && vfs->DeleteSelected().is_ok())
    {
        SyncFromLiveVfs(*vfs, st),
            shell.SetActiveCursor(st.itemCount ? std::min(idx, st.itemCount - 1U) : 0U);
    }
    else if (act == 5U && st.itemCount > 1U)
    {
        std::copy(st.items.begin() + static_cast<std::ptrdiff_t>(idx + 1U),
                  st.items.begin() + static_cast<std::ptrdiff_t>(st.itemCount),
                  st.items.begin() + static_cast<std::ptrdiff_t>(idx)),
            --st.itemCount, shell.SetActiveCursor(std::min(idx, st.itemCount - 1U));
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
    if (ev.key == ShellKey::Enter)
    {
        const std::string_view nn{st.renameBuf.data(), st.renameLen};
        if (!nn.empty())
        {
            auto* vfs = LiveFiles(shell);
            const std::size_t idx =
                st.itemCount ? std::min(shell.ActiveCursor(), st.itemCount - 1U) : 0U;
            (vfs && vfs->RenameSelected(nn).is_ok())
                ? SyncFromLiveVfs(*vfs, st)
                : (st.itemCount ? static_cast<void>(st.items[idx].name.assign(nn)) : void());
        }
        return static_cast<void>(st.renaming = false);
    }
    (void)EditLineInput(st.renameBuf.data(), st.renameBuf.size(), st.renameLen, ev);
}
} // namespace

void InitFilesView(DesktopShell& shell, std::uint64_t) noexcept
{
    auto* st = shell.EmplaceActiveState<FilesViewState>();
    st->driveIdx = 1U;
    if (auto* vfs = LiveFiles(shell))
    {
        st->liveMode = true;
        if (vfs->NavigateTo("/flash").is_ok())
        {
            st->flashMounted = true, st->flashCount = static_cast<std::uint16_t>(vfs->EntryCount());
        }
        if (vfs->NavigateTo("/sd").is_ok())
        {
            st->sdMounted = true, st->sdCount = static_cast<std::uint16_t>(vfs->EntryCount());
            return SyncFromLiveVfs(*vfs, *st), st->tab = 1U, shell.SetActiveCursor(0U);
        }
        if (st->flashMounted && vfs->NavigateTo("/flash").is_ok())
        {
            return st->driveIdx = 0U, SyncFromLiveVfs(*vfs, *st), st->tab = 1U,
                   shell.SetActiveCursor(0U);
        }
        return st->tab = 0U, shell.SetActiveCursor(0U);
    }
    SeedDefaultDirectory(*st), st->tab = 0U, shell.SetActiveCursor(1U);
}
void HandleFilesInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = shell.ActiveStateAs<FilesViewState>();
    if (!st)
    {
        return;
    }
    if (st->renaming)
    {
        return HandleRenameInput(shell, *st, ev);
    }
    if (st->popupOpen)
    {
        return HandleFilePopupKey(shell, *st, ev);
    }
    auto* vfs = LiveFiles(shell);
    if (ev.key == ShellKey::Menu || (ev.key == ShellKey::Char && ev.ascii == 'o'))
    {
        st->popupOpen = true, st->popupCursor = 0U;
    }
    else if (ev.key == ShellKey::Tab)
    {
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % 3U);
        const std::size_t maxIdx =
            (st->itemCount > 0U) ? std::min<std::size_t>(3U, st->itemCount - 1U) : 0U;
        shell.SetActiveCursor((st->tab == 0U) ? st->driveIdx : maxIdx);
        if (st->tab == 2U)
        {
            LoadSelectedPreview(shell, *st);
        }
    }
    else if (ev.key == ShellKey::Back)
    {
        (st->tab == 2U)
            ? static_cast<void>(st->tab = 1U)
            : (st->tab == 1U
                   ? static_cast<void>((st->tab = 0U, shell.SetActiveCursor(st->driveIdx)))
                   : shell.ReturnHome());
    }
    else if (ev.key == ShellKey::Enter && st->tab == 0U)
    {
        st->driveIdx = static_cast<std::uint8_t>(shell.ActiveCursor() % kDrives.size());
        (vfs && vfs->NavigateTo(st->driveIdx ? "/sd" : "/flash").is_ok())
            ? (SyncFromLiveVfs(*vfs, *st), shell.SetActiveCursor(0U))
            : shell.SetActiveCursor((st->itemCount > 3U) ? 3U : 0U);
        st->tab = 1U;
    }
    else if (ev.key == ShellKey::Enter && st->tab == 1U && st->itemCount > 0U)
    {
        if (vfs && st->items[std::min(shell.ActiveCursor(), st->itemCount - 1U)].isDir &&
            vfs->OpenSelected().has_value())
        {
            return SyncFromLiveVfs(*vfs, *st), shell.SetActiveCursor(0U);
        }
        st->tab = 2U;
        LoadSelectedPreview(shell, *st);
    }
    else if (st->tab != 2U)
    {
        StepCursor(shell, ev.key, (st->tab == 0U) ? kDrives.size() : st->itemCount);
        if (st->tab == 1U && vfs && vfs->EntryCount() > 0U)
        {
            vfs->MoveCursor(static_cast<std::int32_t>(shell.ActiveCursor()) -
                            static_cast<std::int32_t>(vfs->CursorIndex()));
        }
    }
}
void BuildFilesNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<FilesViewState>();
    if (!st)
    {
        return AddTabStrip(b, body, {"Roots", "Browse", "Info"}, 0U);
    }
    const auto tab = static_cast<std::uint8_t>(st->tab % 3U);
    (tab == 0U)   ? BuildStorageRoots(shell, *st, b, body)
    : (tab == 2U) ? BuildFilePreview(shell, *st, b, body)
                  : BuildDirectoryBrowser(shell, *st, b, body);
    st->popupOpen ? AddPopupOverlay(b, body, kFileOptions, st->popupCursor, 4, 160) : void();
}
} // namespace gbx::apps::desktop_shell::views
