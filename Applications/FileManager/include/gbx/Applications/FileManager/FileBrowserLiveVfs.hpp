/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: FileManager
 * File:   FileBrowserLiveVfs.hpp
 *
 * Live portable VFS session binding for FileManager replacing static demo seeds
 * with real `/sd`, `/flash`, `/dev`, `/sys`, and `/srv` directory enumeration,
 * file operations (copy, move, rename, delete, mkdir, stat, open), and list
 * scrolling/navigation state.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`; callers provide scratch buffers.
 *   - Enforces read-only protection on `/`, `/flash`, `/dev`, `/sys`, and `/srv`.
 *
 * Concurrency:
 *   - Single-threaded UI/app-loop ownership per session instance.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/FileManager/FileBrowserVfsPort.hpp"

namespace gbx::apps::file_manager
{

/// @brief Live VFS-backed browser controller with sorting, clipboard, info, open & scrolling.
class FileBrowserLiveVfs
{
public:
    static constexpr std::size_t kMaxEntries = FileBrowserModel::kMaxEntries;
    static constexpr std::size_t kMaxPathBytes = FileBrowserModel::kMaxPathBytes;
    static constexpr std::size_t kDefaultVisibleRows = 7U;

    explicit FileBrowserLiveVfs(IFileSystemPort& fs) noexcept
        : m_fs(fs)
    {
    }

    /// @brief Navigates to `rawPath` and reloads entries directly from the live VFS port.
    [[nodiscard]] foundation::Status NavigateTo(std::string_view rawPath) noexcept
    {
        foundation::StaticString<kMaxPathBytes> norm{};
        if (const auto st = FileBrowserVfsHelpers::ValidatePath(rawPath, norm); !st.is_ok())
        {
            return st;
        }
        std::array<VfsRawEntry, kMaxEntries> raw{};
        const auto count = m_fs.ListDirectory(norm.view(), raw);
        if (!count.has_value())
        {
            return count.error();
        }
        m_currentPath = norm;
        m_listingValid = true;
        m_entryCount = 0U;
        const std::size_t rawCount = std::min(count.value(), raw.size());
        for (std::size_t i = 0U; i < rawCount && m_entryCount < kMaxEntries; ++i)
        {
            foundation::StaticString<kMaxPathBytes> full{};
            if (!foundation::join_single_path_component(norm.view(), raw[i].name.view(), full)
                     .is_ok())
            {
                continue;
            }
            FileEntry& dst = m_entries[m_entryCount++];
            dst = FileEntry{};
            (void)dst.path.assign(full.view());
            dst.name = raw[i].name;
            dst.kind = raw[i].kind;
            dst.sizeBytes = raw[i].sizeBytes;
        }
        m_cursor = 0U;
        m_scrollOffset = 0U;
        SortEntries();
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status Refresh() noexcept { return NavigateTo(m_currentPath.view()); }

    [[nodiscard]] foundation::Status NavigateUp() noexcept
    {
        if (m_currentPath.view() == "/" || m_currentPath.view().empty())
        {
            return foundation::Status{foundation::StatusCode::OutOfRange};
        }
        return NavigateTo(foundation::PathView{m_currentPath.view()}.parent_path().view());
    }

    void MoveCursor(std::int32_t delta, std::size_t windowRows = kDefaultVisibleRows) noexcept
    {
        if (m_entryCount == 0U)
        {
            m_cursor = 0U;
            m_scrollOffset = 0U;
            return;
        }
        m_cursor = static_cast<std::size_t>(
            std::clamp<std::int64_t>(static_cast<std::int64_t>(m_cursor) + delta, 0,
                                     static_cast<std::int64_t>(m_entryCount - 1U)));
        const std::size_t win = (windowRows == 0U) ? 1U : windowRows;
        if (m_cursor < m_scrollOffset)
        {
            m_scrollOffset = m_cursor;
        }
        else if (m_cursor >= m_scrollOffset + win)
        {
            m_scrollOffset = m_cursor - win + 1U;
        }
    }

    void SetSortMode(SortMode mode) noexcept
    {
        m_sortMode = mode;
        SortEntries();
    }

    [[nodiscard]] foundation::Status CreateDirectory(std::string_view name) noexcept
    {
        if (FileBrowserVfsHelpers::IsReadOnly(m_currentPath.view()))
        {
            return foundation::Status{foundation::StatusCode::ReadOnlyFileSystem};
        }
        foundation::StaticString<kMaxPathBytes> target{};
        if (const auto st =
                foundation::join_single_path_component(m_currentPath.view(), name, target);
            !st.is_ok())
        {
            return st;
        }
        const auto st = m_fs.CreateDirectory(target.view());
        return st.is_ok() ? RefreshAfterChange(target.view()) : st;
    }

    [[nodiscard]] foundation::Status RenameSelected(std::string_view newName) noexcept
    {
        const FileEntry* entry = SelectedEntry();
        if (entry == nullptr)
        {
            return foundation::Status{foundation::StatusCode::NotFound};
        }
        if (FileBrowserVfsHelpers::IsReadOnly(entry->path.view()))
        {
            return foundation::Status{foundation::StatusCode::ReadOnlyFileSystem};
        }
        foundation::StaticString<kMaxPathBytes> target{};
        if (const auto st =
                foundation::join_single_path_component(m_currentPath.view(), newName, target);
            !st.is_ok())
        {
            return st;
        }
        const auto st = m_fs.Rename(entry->path.view(), target.view());
        return st.is_ok() ? RefreshAfterChange(target.view()) : st;
    }

    [[nodiscard]] foundation::Status DeleteSelected() noexcept
    {
        const FileEntry* entry = SelectedEntry();
        if (entry == nullptr)
        {
            return foundation::Status{foundation::StatusCode::NotFound};
        }
        if (FileBrowserVfsHelpers::IsReadOnly(entry->path.view()))
        {
            return foundation::Status{foundation::StatusCode::ReadOnlyFileSystem};
        }
        const auto st = m_fs.Remove(entry->path.view());
        return st.is_ok() ? RefreshAfterChange() : st;
    }

    [[nodiscard]] foundation::Status StageSelected(ClipboardOp op) noexcept
    {
        const FileEntry* entry = SelectedEntry();
        if (entry == nullptr || op == ClipboardOp::None)
        {
            return foundation::Status{entry == nullptr ? foundation::StatusCode::NotFound
                                                       : foundation::StatusCode::InvalidArgument};
        }
        if (op == ClipboardOp::Move && FileBrowserVfsHelpers::IsReadOnly(entry->path.view()))
        {
            return foundation::Status{foundation::StatusCode::ReadOnlyFileSystem};
        }
        m_clipboardPath = entry->path;
        m_clipboardOp = op;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status PasteIntoCurrent(std::span<std::uint8_t> scratch) noexcept
    {
        if (m_clipboardOp == ClipboardOp::None)
        {
            return foundation::Status{foundation::StatusCode::InvalidState};
        }
        if (FileBrowserVfsHelpers::IsReadOnly(m_currentPath.view()))
        {
            return foundation::Status{foundation::StatusCode::ReadOnlyFileSystem};
        }
        foundation::StaticString<kMaxPathBytes> dst{};
        const auto name = foundation::PathView{m_clipboardPath.view()}.file_name();
        if (const auto st = foundation::join_single_path_component(m_currentPath.view(), name, dst);
            !st.is_ok())
        {
            return st;
        }
        if (foundation::AsciiText::EqualsIgnoreCase(m_clipboardPath.view(), dst.view()))
            return foundation::StatusCode::InvalidArgument;
        const auto st = (m_clipboardOp == ClipboardOp::Copy)
                            ? m_fs.CopyFile(m_clipboardPath.view(), dst.view(), scratch)
                            : m_fs.Rename(m_clipboardPath.view(), dst.view());
        if (!st.is_ok())
        {
            return st;
        }
        if (m_clipboardOp == ClipboardOp::Move)
        {
            m_clipboardOp = ClipboardOp::None;
            m_clipboardPath.clear();
        }
        return RefreshAfterChange(dst.view());
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    FormatSelectedInfo(std::span<char> outBuf) const noexcept
    {
        const FileEntry* entry = SelectedEntry();
        if (entry == nullptr)
        {
            return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
        }
        const auto info = m_fs.Stat(entry->path.view());
        if (!info.has_value())
        {
            return foundation::unexpected(info.error());
        }
        foundation::StaticString<192U> text{};
        const std::string_view kindLabel =
            (info->kind == FileKind::Directory)
                ? "DIR"
                : ((info->kind == FileKind::Device) ? "DEV" : "FILE");
        if (!text.assign(entry->name.view()) || !text.append(" [") || !text.append(kindLabel) ||
            !text.append("] ") || !text.append_unsigned(info->sizeBytes) || !text.append(" B") ||
            outBuf.size() <= text.size())
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::BufferTooSmall});
        }
        std::copy_n(text.view().data(), text.size(), outBuf.data());
        outBuf[text.size()] = '\0';
        return text.size();
    }

    [[nodiscard]] foundation::Expected<OpenActionKind> OpenSelected() noexcept
    {
        const FileEntry* entry = SelectedEntry();
        if (entry == nullptr)
        {
            return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
        }
        if (entry->kind == FileKind::Directory)
        {
            const auto st = NavigateTo(entry->path.view());
            return st.is_ok()
                       ? foundation::Expected<OpenActionKind>{OpenActionKind::EnteredDirectory}
                       : foundation::unexpected(st);
        }
        return FileBrowserVfsHelpers::ClassifyFile(entry->name.view());
    }

    [[nodiscard]] std::string_view CurrentPath() const noexcept { return m_currentPath.view(); }
    [[nodiscard]] bool HasListing() const noexcept { return m_listingValid; }
    [[nodiscard]] std::size_t EntryCount() const noexcept { return m_entryCount; }
    [[nodiscard]] std::size_t CursorIndex() const noexcept { return m_cursor; }
    [[nodiscard]] std::size_t ScrollOffset() const noexcept { return m_scrollOffset; }
    [[nodiscard]] SortMode CurrentSortMode() const noexcept { return m_sortMode; }
    [[nodiscard]] ClipboardOp ActiveClipboardOp() const noexcept { return m_clipboardOp; }
    [[nodiscard]] const FileEntry* EntryAt(std::size_t idx) const noexcept
    {
        return (idx < m_entryCount) ? &m_entries[idx] : nullptr;
    }
    [[nodiscard]] const FileEntry* SelectedEntry() const noexcept
    {
        return (m_cursor < m_entryCount) ? &m_entries[m_cursor] : nullptr;
    }

private:
    // Re-select the new path after sorting, or the nearest surviving row after deletion.
    [[nodiscard]] foundation::Status RefreshAfterChange(std::string_view target = {}) noexcept
    {
        auto index = m_cursor;
        if (const auto st = Refresh(); !st)
        {
            // The mutation committed. Previously cached rows are unsafe to act on.
            m_entryCount = m_cursor = m_scrollOffset = 0U;
            m_listingValid = false;
            return st;
        }
        for (std::size_t i = 0; i < m_entryCount; ++i)
        {
            if (m_entries[i].path.view() == target)
            {
                index = i;
                break;
            }
        }
        MoveCursor(static_cast<std::int32_t>(index));
        return foundation::Status::ok();
    }

    void SortEntries() noexcept
    {
        for (std::size_t i = 1U; i < m_entryCount; ++i)
        {
            const FileEntry key = m_entries[i];
            std::size_t j = i;
            while (j > 0U && FileBrowserVfsHelpers::ComesBefore(key, m_entries[j - 1U], m_sortMode))
            {
                m_entries[j] = m_entries[j - 1U];
                --j;
            }
            m_entries[j] = key;
        }
    }

    IFileSystemPort& m_fs;
    foundation::StaticString<kMaxPathBytes> m_currentPath{"/sd"};
    foundation::StaticString<kMaxPathBytes> m_clipboardPath{};
    std::array<FileEntry, kMaxEntries> m_entries{};
    std::size_t m_entryCount{0U};
    std::size_t m_cursor{0U};
    std::size_t m_scrollOffset{0U};
    SortMode m_sortMode{SortMode::NameAsc};
    ClipboardOp m_clipboardOp{ClipboardOp::None};
    bool m_listingValid{};
};

} // namespace gbx::apps::file_manager
