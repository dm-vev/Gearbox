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
#include "gbx/Api/Graphics/E72Renderer.hpp"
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
    return sh.LiveContext() ? sh.LiveContext()->files : nullptr;
}
void SyncFromLiveVfs(file_manager::FileBrowserLiveVfs& vfs, FilesViewState& st) noexcept
{
    st.itemCount = 0U;
    for (std::size_t i = 0U; i < std::min<std::size_t>(vfs.EntryCount(), st.items.size()); ++i)
    {
        if (const auto* e = vfs.EntryAt(i))
        {
            auto& slot = st.items[st.itemCount++];
            slot.isDir = (e->kind == file_manager::FileKind::Directory), slot.modified = "VFS";
            (void)slot.name.assign(e->name.view());
            if (slot.isDir)
            {
                (void)slot.name.append("/"), (void)slot.sizeDate.assign("DIR"),
                    slot.sizeOnly = "--", slot.typeLabel = "Folder";
                continue;
            }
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
        (void)slot.name.assign(s.name), (void)slot.sizeDate.assign(s.sizeDate),
            slot.sizeOnly = s.sizeOnly, slot.modified = s.modified, slot.typeLabel = s.typeLabel,
            slot.isDir = s.isDir;
    }
}
void DrawFilesBackdrop(const void* ctx, api::graphics::Rgb565Canvas& canvas, std::int32_t x,
                       std::int32_t y, std::int32_t w, std::int32_t h) noexcept
{
    using R = api::graphics::e72::E72Renderer;
    const auto selRow = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(ctx));
    R::FillRoundGradV(canvas, x, y, w, h, 0, R::C565(0x528AU), R::C565(0x4228U)),
        R::FillRect(canvas, x, y, w, 20, R::C565(0x5ACBU)),
        R::FillRect(canvas, x, y + 19, w, 1, R::C565(0x3186U));
    if (selRow >= 0 && selRow < 5)
    {
        const std::int32_t ry = y + 22 + selRow * 32;
        R::FillRoundGradV(canvas, x + 4, ry, w - 14, 30, 3, R::C565(0x6B4DU), R::C565(0x4A69U)),
            R::StrokeRoundRect(canvas, x + 4, ry, w - 14, 30, 3, R::C565(0x9CF3U));
    }
}
std::array<PixelViewportCallback, 5U> g_fileBgs{{
    {DrawFilesBackdrop, reinterpret_cast<const void*>(0U)},
    {DrawFilesBackdrop, reinterpret_cast<const void*>(1U)},
    {DrawFilesBackdrop, reinterpret_cast<const void*>(2U)},
    {DrawFilesBackdrop, reinterpret_cast<const void*>(3U)},
    {DrawFilesBackdrop, reinterpret_cast<const void*>(4U)},
}};

void BuildDirectoryBrowser(const DesktopShell& shell, const FilesViewState& st, UiBuilder& b,
                           NodeId body) noexcept
{
    auto& sc = SharedScratch();
    const std::size_t total = st.itemCount,
                      sel = total ? std::min(shell.ActiveCursor(), total - 1U) : 0U;
    constexpr std::size_t kVisible = 5U;
    const std::size_t top = (sel >= kVisible) ? (sel - kVisible + 1U) : 0U;
    const std::size_t visSel =
        (total > 0U && sel >= top) ? std::min<std::size_t>(sel - top, 4U) : 0U;
    const NodeId ov = b.AddNode(body, UiNodeKind::Overlay, 0, UiSizeMode::Fill);
    const NodeId bg = b.AddNode(ov, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill);
    b.Tree().Node(bg).flags |= kFlagAccent, b.Tree().Node(bg).userData = &g_fileBgs[visSel];
    const NodeId fg = b.AddNode(ov, UiNodeKind::VStack, 0, UiSizeMode::Fill);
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
    const auto* vfs = shell.LiveContext() ? shell.LiveContext()->files : nullptr;
    const NodeId pl = b.AddNode(hdr, UiNodeKind::Label, 20, UiSizeMode::Fixed),
                 cl = b.AddNode(hdr, UiNodeKind::Label, 20, UiSizeMode::Fixed);
    b.Tree().Node(pl).font = E72FontFace::Bold14, b.Tree().Node(pl).customColor = 0xFFFFU,
    b.SetTexts(pl, vfs ? vfs->CurrentPath() : kDrives[st.driveIdx % kDrives.size()].path);
    auto& cn = b.Tree().Node(cl);
    cn.wMode = UiSizeMode::Fixed, cn.fixedW = 78, cn.font = E72FontFace::Title16,
    cn.align = E72TextAlign::End, cn.customColor = 0xFFFFU, b.SetTexts(cl, sc.labels[7U].view());
    const NodeId list = b.AddNode(fg, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    for (std::size_t row = 0U; row < kVisible && (top + row) < total; ++row)
    {
        const auto& item = st.items[top + row];
        const NodeId r = b.AddNode(list, UiNodeKind::ListRow, 32, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(r);
        rn.icon = item.isDir ? E72IconId::Folder : E72IconId::Files, rn.iconSize = E72IconSize::S24,
        rn.font = E72FontFace::Title16, rn.i0 = 1, rn.i1 = 1,
        b.SetTexts(r, item.name.view(), item.sizeDate.view());
    }
    st.renaming
        ? AddSymbianInput(b, body, {st.renameBuf.data(), st.renameLen}, "Rename to...", true)
        : void();
    (total > kVisible) ? AddAppScrollbar(b, body, 46, 162, kVisible, total, top) : void();
}

void BuildFilePreview(const DesktopShell& shell, const FilesViewState& st, UiBuilder& b,
                      NodeId body) noexcept
{
    const FileRowItem* it =
        st.itemCount ? &st.items[std::min(shell.ActiveCursor(), st.itemCount - 1U)] : nullptr;
    const auto* vfs = shell.LiveContext() ? shell.LiveContext()->files : nullptr;
    app_seeds::BuildFilesPreviewView(b, body, it ? it->sizeOnly : "0 B", it ? it->modified : "--",
                                     it ? it->typeLabel : "Unknown",
                                     vfs ? vfs->CurrentPath()
                                         : kDrives[st.driveIdx % kDrives.size()].path,
                                     st.preview, st.previewCount);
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
        (st.tab == 2U) ? LoadFilePreviewLines(shell, st.preview, st.previewCount) : void();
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
        std::array<std::uint8_t, 512U> s{};
        vfs->PasteIntoCurrent(s).is_ok() ? SyncFromLiveVfs(*vfs, st) : void();
    }
    else if (act == 4U && st.itemCount && !st.items[idx].isDir)
    {
        const std::string_view nm = st.items[idx].name.view();
        st.renameLen = std::min(nm.size(), st.renameBuf.size() - 1U),
        std::copy_n(nm.data(), st.renameLen, st.renameBuf.data()),
        st.renameBuf[st.renameLen] = '\0', st.renaming = true;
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
    if (ev.key != ShellKey::Enter)
    {
        return static_cast<void>(
            EditLineInput(st.renameBuf.data(), st.renameBuf.size(), st.renameLen, ev));
    }
    if (const std::string_view nn{st.renameBuf.data(), st.renameLen}; !nn.empty())
    {
        auto* vfs = LiveFiles(shell);
        const std::size_t idx =
            st.itemCount ? std::min(shell.ActiveCursor(), st.itemCount - 1U) : 0U;
        (vfs && vfs->RenameSelected(nn).is_ok())
            ? SyncFromLiveVfs(*vfs, st)
            : (st.itemCount ? static_cast<void>(st.items[idx].name.assign(nn)) : void());
    }
    st.renaming = false;
}
} // namespace

void InitFilesView(DesktopShell& shell, std::uint64_t) noexcept
{
    auto* st = shell.EmplaceActiveState<FilesViewState>();
    st->driveIdx = 1U;
    auto* vfs = LiveFiles(shell);
    if (!vfs)
    {
        return SeedDefaultDirectory(*st), st->tab = 0U, shell.SetActiveCursor(1U);
    }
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
    (st->flashMounted && vfs->NavigateTo("/flash").is_ok())
        ? (st->driveIdx = 0U, SyncFromLiveVfs(*vfs, *st), st->tab = 1U, shell.SetActiveCursor(0U))
        : (st->tab = 0U, shell.SetActiveCursor(0U));
}
void HandleFilesInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = shell.ActiveStateAs<FilesViewState>();
    if (!st)
    {
        return;
    }
    if (st->renaming || st->popupOpen)
    {
        return st->renaming ? HandleRenameInput(shell, *st, ev)
                            : HandleFilePopupKey(shell, *st, ev);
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
        (st->tab == 2U) ? LoadFilePreviewLines(shell, st->preview, st->previewCount) : void();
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
        st->tab = 2U, LoadFilePreviewLines(shell, st->preview, st->previewCount);
    }
    else if (st->tab != 2U)
    {
        StepCursor(shell, ev.key, (st->tab == 0U) ? kDrives.size() : st->itemCount);
        (st->tab == 1U && vfs && vfs->EntryCount() > 0U)
            ? vfs->MoveCursor(static_cast<std::int32_t>(shell.ActiveCursor()) -
                              static_cast<std::int32_t>(vfs->CursorIndex()))
            : void();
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
    (tab == 0U)   ? app_seeds::BuildFilesRootsView(shell, b, body, st->liveMode, st->flashMounted,
                                                   st->flashCount, st->sdMounted, st->sdCount)
    : (tab == 2U) ? BuildFilePreview(shell, *st, b, body)
                  : BuildDirectoryBrowser(shell, *st, b, body);
    st->popupOpen ? AddPopupOverlay(b, body, kFileOptions, st->popupCursor, 4, 160) : void();
}
} // namespace gbx::apps::desktop_shell::views
