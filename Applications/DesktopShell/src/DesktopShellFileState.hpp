// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
#pragma once

#include "DesktopShellSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"

namespace gbx::apps::desktop_shell::views
{
struct FilesViewState
{
    using Browser = file_manager::FileBrowserLiveVfs;
    Browser* binding{};
    std::string_view notice{};
    std::array<seeds::FileRowItem, Browser::kMaxEntries> items{};
    std::array<foundation::StaticString<46U>, 4U> preview{};
    std::array<char, file_manager::FileBrowserModel::kMaxNameBytes + 1> renameBuf{};
    std::size_t itemCount{0U}, previewCount{0U}, renameLen{0U};
    std::uint8_t tab{0U}, driveIdx{1U}, popupCursor{0U};
    bool popupOpen{false}, renaming{false};
};

inline file_manager::FileBrowserLiveVfs* LiveFiles(const DesktopShell& sh) noexcept
{
    return sh.LiveContext() ? sh.LiveContext()->files : nullptr;
}
inline void SyncFromLiveVfs(DesktopShell& shell, FilesViewState& st) noexcept
{
    const auto& vfs = *st.binding;
    shell.SetActiveCursor(vfs.CursorIndex());
    st.tab = 1U;
    st.itemCount = vfs.EntryCount();
    for (std::size_t i = 0; i < st.itemCount; ++i)
    {
        const auto& entry = *vfs.EntryAt(i);
        auto& slot = st.items[i];
        slot.isDir = entry.kind == file_manager::FileKind::Directory;
        slot.modified = "VFS";
        (void)slot.name.assign(entry.name.view());
        if (slot.isDir)
        {
            (void)slot.name.append("/");
            (void)slot.sizeDate.assign("DIR");
            slot.sizeOnly = "--";
            slot.typeLabel = "Folder";
            continue;
        }
        std::array<char, 20U> buf{};
        (void)slot.sizeDate.assign(foundation::BufferWriter{buf}
                                       .write_u64((entry.sizeBytes + 1023ULL) / 1024U)
                                       .write(" KB")
                                       .view());
        slot.sizeOnly = slot.sizeDate.view();
        slot.typeLabel = "File";
    }
}

inline void SeedDefaultDirectory(FilesViewState& st) noexcept
{
    st.itemCount = 0U;
    for (const auto& s : seeds::kDefaultFiles)
    {
        auto& slot = st.items[st.itemCount++];
        (void)slot.name.assign(s.name), (void)slot.sizeDate.assign(s.sizeDate),
            slot.sizeOnly = s.sizeOnly, slot.modified = s.modified, slot.typeLabel = s.typeLabel,
            slot.isDir = s.isDir;
    }
}

inline void FinishFileChange(DesktopShell& shell, FilesViewState& st, foundation::Status result,
                             std::string_view error) noexcept
{
    if (result)
        return SyncFromLiveVfs(shell, st);
    if (!st.binding->HasListing())
    {
        // The operation completed, but the directory could not be reloaded.
        st.itemCount = 0;
        st.tab = 0;
        shell.SetActiveCursor(st.driveIdx);
        st.notice = "Cannot read directory";
    }
    else
        st.notice = error;
}
} // namespace gbx::apps::desktop_shell::views
