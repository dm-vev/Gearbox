// Gearbox6 OS — Layer 4 DesktopShell — DesktopShellSystemViews.cpp
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"
#include "gbx/Applications/FileManager/FileBrowserModel.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>
namespace gbx::apps::desktop_shell::views
{
namespace
{
using namespace api::user_interface::tree;

struct DriveRootSpec
{
    std::string_view name, usage, path;
    std::int32_t used, total;
    bool amber;
};

struct FileRowItem
{
    foundation::StaticString<28U> name{};
    foundation::StaticString<20U> sizeDate{};
    std::string_view sizeOnly{}, modified{}, typeLabel{};
    bool isDir{false};
};

struct FilesViewState
{
    file_manager::FileBrowserModel model{};
    std::array<FileRowItem, 8U> items{};
    std::size_t itemCount{0U};
    std::uint8_t tab{0U}, driveIdx{1U}, popupCursor{0U};
    bool popupOpen{false};
};

constexpr std::array<DriveRootSpec, 3U> kDrives{{
    {"Internal Flash", "3.1 / 8 MB", "FLASH:/sys/", 31, 80, false},
    {"microSD Card", "29.4 / 32 GB", "SD:/maps/osm/", 294, 320, true},
    {"Bridge Share", "Online", "BRIDGE:/share/", 100, 100, false},
}};

constexpr std::array<std::string_view, 7U> kFileOptions{"Open",   "Copy",  "Move",   "Rename",
                                                        "Delete", "Paste", "Up (..)"};

constexpr std::array<std::string_view, 3U> kPreviewLines{
    "18:02:11  Relay started", "18:03:28  Peer Ridge connected", "18:04:03  Packet 418 forwarded"};

struct SeedSpec
{
    std::string_view name, sizeDate, sizeOnly, modified, typeLabel;
    bool isDir;
};
constexpr std::array<SeedSpec, 3U> kDefaultFiles{{
    {"z14/", "26 Dec", "--", "26 Dec 2026", "Folder", true}, {"books/", "24 Dec", "--", "24 Dec 2026", "Folder", true},
    {"relay_log.txt", "18 KB 26 Dec", "18 KB", "26 Dec 2026", "Plain text", false},
}};
file_manager::FileBrowserLiveVfs* LiveFiles(DesktopShell& sh) noexcept
{
    return (sh.LiveContext() != nullptr) ? sh.LiveContext()->files : nullptr;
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

void BuildStorageRoots(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    AddTabStrip(b, body, {"Roots", "Browse", "Info"}, 0U);
    const NodeId panel = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(panel);
    pn.padX = 4, pn.padY = 8, pn.gap = 8;
    const auto* ctx = shell.LiveContext();
    const std::size_t sel = std::min<std::size_t>(shell.ActiveCursor(), kDrives.size() - 1U);
    for (std::size_t i = 0U; i < kDrives.size(); ++i)
    {
        const auto& d = kDrives[i];
        std::string_view usage = d.usage;
        std::int32_t used = d.used, total = d.total;
        FormatLiveDriveStats(ctx, i, usage, used, total);
        if (ctx != nullptr && i == 2U)
            usage = ctx->bridgeStatus.bridgeConnected ? "Online" : "Offline",
            used = ctx->bridgeStatus.bridgeConnected ? 1 : 0, total = 1;
        const NodeId bar = b.AddNode(panel, UiNodeKind::ProgressBar, 46, UiSizeMode::Fixed);
        auto& bn = b.Tree().Node(bar);
        bn.flags |= static_cast<std::uint8_t>(kFlagExpanded | (d.amber ? kFlagAccent : kFlagNone) |
                                              ((i == sel) ? kFlagActive : kFlagNone));
        bn.i0 = used, bn.i1 = total, b.SetTexts(bar, d.name, usage);
    }
}

void BuildDirectoryBrowser(const DesktopShell& shell, const FilesViewState& st, UiBuilder& b,
                           NodeId body) noexcept
{
    auto& sc = SharedScratch();
    AddTabStrip(b, body, {"Roots", "Browse", "Info"}, 1U);
    const std::size_t total = st.itemCount, sel = total ? std::min(shell.ActiveCursor(), total - 1U) : 0U;
    std::array<char, 16U> cntBuf{};
    (void)sc.labels[7U].assign(
        foundation::BufferWriter{cntBuf}.write_u64(total ? (sel + 1U) : 0U).write("/").write_u64(total).view());
    const NodeId hdr = b.AddNode(body, UiNodeKind::ChatHeader, 24, UiSizeMode::Fixed);
    b.Tree().Node(hdr).icon = E72IconId::Folder;
    const auto* vfs = (shell.LiveContext() != nullptr) ? shell.LiveContext()->files : nullptr;
    b.SetTexts(hdr, vfs ? vfs->CurrentPath() : kDrives[st.driveIdx % kDrives.size()].path,
               sc.labels[7U].view());
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    constexpr std::size_t kVisible = 5U;
    const std::size_t top = (sel >= kVisible) ? (sel - kVisible + 1U) : 0U;
    for (std::size_t row = 0U; row < kVisible && (top + row) < total; ++row)
    {
        const auto& item = st.items[top + row];
        auto& rn = b.Tree().Node(b.AddNode(list, UiNodeKind::ListRow, 29, UiSizeMode::Fixed));
        rn.icon = item.isDir ? E72IconId::Folder : E72IconId::Files;
        rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Title16, rn.i0 = rn.i1 = 1;
        rn.flags |= ((top + row) == sel) ? static_cast<std::uint8_t>(kFlagSelected) : 0U;
        b.SetTexts(static_cast<NodeId>(&rn - &b.Tree().Node(0U)), item.name.view(), item.sizeDate.view());
    }
    if (total > kVisible)
    {
        auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 72, 6, 140));
        sn.i0 = static_cast<std::int32_t>(kVisible), sn.i1 = static_cast<std::int32_t>(total),
        sn.i2 = static_cast<std::int32_t>(top);
    }
}

void BuildFilePreview(const DesktopShell& shell, const FilesViewState& st, UiBuilder& b,
                      NodeId body) noexcept
{
    AddTabStrip(b, body, {"Roots", "Browse", "Info"}, 2U);
    const std::size_t idx =
        (st.itemCount > 0U) ? std::min(shell.ActiveCursor(), st.itemCount - 1U) : 0U;
    const FileRowItem* item = (st.itemCount > 0U) ? &st.items[idx] : nullptr;
    AddInfoRow(b, body, "Size", item != nullptr ? item->sizeOnly : "0 B", true);
    AddInfoRow(b, body, "Modified", item != nullptr ? item->modified : "--");
    AddInfoRow(b, body, "Type", item != nullptr ? item->typeLabel : "Unknown");
    const auto* vfs = (shell.LiveContext() != nullptr) ? shell.LiveContext()->files : nullptr;
    AddInfoRow(b, body, "Path",
               vfs ? vfs->CurrentPath() : kDrives[st.driveIdx % kDrives.size()].path);
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    auto& pn = b.Tree().Node(paper);
    pn.padX = 8, pn.padY = 4, pn.gap = 2;
    if (vfs != nullptr)
    {
        return BuildLiveFilePreviewNodes(*vfs, item == nullptr || item->isDir, b, paper);
    }
    for (const auto line : kPreviewLines)
    {
        const NodeId ln = b.AddNode(paper, UiNodeKind::Label, 18, UiSizeMode::Fixed);
        b.Tree().Node(ln).font = E72FontFace::Mono14, b.Tree().Node(ln).flags |= kFlagDarkBg;
        b.SetTexts(ln, line);
    }
}

void ApplyFilePopupAction(DesktopShell& shell, FilesViewState& st) noexcept
{
    const auto act = static_cast<std::uint8_t>(st.popupCursor % kFileOptions.size());
    st.popupOpen = false;
    const std::size_t idx = st.itemCount ? std::min(shell.ActiveCursor(), st.itemCount - 1U) : 0U;
    auto* vfs = LiveFiles(shell);
    std::array<std::uint8_t, 256U> scratch{};
    if (act == 5U && vfs && vfs->PasteIntoCurrent(scratch).is_ok())
        return SyncFromLiveVfs(*vfs, st);
    if (act == 6U && vfs && vfs->NavigateUp().is_ok())
        return SyncFromLiveVfs(*vfs, st), shell.SetActiveCursor(0U);
    if (act == 0U)
    {
        (vfs && act == 0U && vfs->EntryCount() && vfs->OpenSelected().has_value())
            ? (SyncFromLiveVfs(*vfs, st), shell.SetActiveCursor(0U))
            : static_cast<void>(st.tab = (st.tab == 0U) ? 1U : 2U);
    }
    else if (act == 1U || act == 2U)
    {
        (vfs && vfs->EntryCount())
            ? static_cast<void>(vfs->StageSelected(act == 1U ? file_manager::ClipboardOp::Copy
                                                             : file_manager::ClipboardOp::Move))
            : static_cast<void>(act == 1U ? st.model.StageCopy("/sd/README.md")
                                          : st.model.StageMove("/sd/README.md"));
    }
    else if (act == 3U && st.itemCount && !st.items[idx].isDir)
    {
        if (vfs)
            (void)(vfs->RenameSelected("renamed.bak").is_ok() ? (SyncFromLiveVfs(*vfs, st), true)
                                                              : false);
        else
            (void)st.items[idx].name.assign("relay_log_old.txt");
    }
    else if (act == 4U && st.itemCount && vfs && vfs->DeleteSelected().is_ok())
    {
        SyncFromLiveVfs(*vfs, st),
            shell.SetActiveCursor(st.itemCount ? std::min(idx, st.itemCount - 1U) : 0U);
    }
    else if (act == 4U && st.itemCount > 1U)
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
    (ev.key == ShellKey::Back || ev.key == ShellKey::Backspace || ev.key == ShellKey::Menu)
        ? static_cast<void>(st.popupOpen = false)
    : (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        ? static_cast<void>(st.popupCursor = static_cast<std::uint8_t>(
                                (st.popupCursor + ((ev.key == ShellKey::Up) ? (n - 1U) : 1U)) % n))
    : (ev.key == ShellKey::Enter) ? ApplyFilePopupAction(shell, st)
                                  : static_cast<void>(0);
}
} // namespace

void InitFilesView(DesktopShell& shell, std::uint64_t) noexcept
{
    auto* st = shell.EmplaceActiveState<FilesViewState>();
    if (auto* vfs = LiveFiles(shell); vfs != nullptr)
    {
        if (vfs->NavigateTo("/sd").is_ok())
            return st->driveIdx = 1U, SyncFromLiveVfs(*vfs, *st), st->tab = 1U,
                   shell.SetActiveCursor(0U);
        if (vfs->NavigateTo("/flash").is_ok())
            return st->driveIdx = 0U, SyncFromLiveVfs(*vfs, *st), st->tab = 1U,
                   shell.SetActiveCursor(0U);
        return st->itemCount = 0U, st->driveIdx = 0U, st->tab = 0U, shell.SetActiveCursor(0U);
    }
    st->driveIdx = 1U, SeedDefaultDirectory(*st), st->tab = 0U, shell.SetActiveCursor(1U);
}
void HandleFilesInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = shell.ActiveStateAs<FilesViewState>();
    if (!st)
    {
        return;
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
    }
    else if (ev.key == ShellKey::Back || ev.key == ShellKey::Backspace)
    {
        if (st->tab == 2U)
            st->tab = 1U;
        else if (st->tab == 1U && vfs && vfs->CurrentPath() != "/sd" &&
                 vfs->CurrentPath() != "/flash" && vfs->NavigateUp().is_ok())
            SyncFromLiveVfs(*vfs, *st), shell.SetActiveCursor(0U);
        else if (st->tab == 1U)
            st->tab = 0U, shell.SetActiveCursor(st->driveIdx);
        else
            shell.ReturnHome();
    }
    else if (ev.key == ShellKey::Enter && st->tab == 0U)
    {
        st->driveIdx = static_cast<std::uint8_t>(shell.ActiveCursor() % kDrives.size());
        if (vfs && st->driveIdx == 2U)
        {
            return shell.OpenApp(ActiveAppId::Profiles, 0ULL), shell.SetActiveSubTab(4U);
        }
        (vfs && st->driveIdx < 2U && vfs->NavigateTo(st->driveIdx ? "/sd" : "/flash").is_ok())
            ? (SyncFromLiveVfs(*vfs, *st), shell.SetActiveCursor(0U))
            : shell.SetActiveCursor((st->itemCount > 3U) ? 3U : 0U);
        st->tab = 1U;
    }
    else if (ev.key == ShellKey::Enter && st->tab == 1U && st->itemCount > 0U)
    {
        (vfs && st->items[std::min(shell.ActiveCursor(), st->itemCount - 1U)].isDir &&
         vfs->OpenSelected().has_value())
            ? (SyncFromLiveVfs(*vfs, *st), shell.SetActiveCursor(0U))
            : static_cast<void>(st->tab = 2U);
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
    (tab == 0U)   ? BuildStorageRoots(shell, b, body)
    : (tab == 2U) ? BuildFilePreview(shell, *st, b, body)
                  : BuildDirectoryBrowser(shell, *st, b, body);
    if (st->popupOpen)
    {
        AddPopupOverlay(b, body, kFileOptions, st->popupCursor, 4, 160);
    }
}
} // namespace gbx::apps::desktop_shell::views
