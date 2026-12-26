/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   FileBrowserModel.hpp
 *
 * Declares the zero-heap virtual filesystem browser model supporting sorted
 * directory views, multi-selection, copy/move clipboard staging, read-only
 * mount protection, and CRC-sealed view checkpointing.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::file_manager
{

/// Ordering applied when rebuilding the visible directory listing.
enum class SortMode : std::uint8_t
{
    NameAsc = 0U,
    NameDesc = 1U,
    SizeDesc = 2U,
    KindAsc = 3U,
};

/// Logical entry type displayed by the file manager.
enum class FileKind : std::uint8_t
{
    Directory = 0U,
    RegularFile = 1U,
    Device = 2U,
};

/// Pending clipboard operation for copy/move workflows.
enum class ClipboardOp : std::uint8_t
{
    None = 0U,
    Copy = 1U,
    Move = 2U,
};

/// Single in-memory directory tree entry.
struct FileEntry
{
    gbx::foundation::StaticString<112U> path{}; ///< Normalized absolute VFS path.
    gbx::foundation::StaticString<40U> name{};  ///< Cached basename for sorting/rendering.
    FileKind kind{FileKind::RegularFile};       ///< Entry kind (directory, file, device).
    std::uint32_t sizeBytes{0U};                ///< Size in bytes (0 for directories/devices).
    bool selected{false};                       ///< True when marked in multi-selection.
};

/// Zero-heap VFS browser model with read-only mount guards and checkpoint persistence.
class FileBrowserModel
{
public:
    static constexpr std::size_t kMaxEntries = 48U;
    static constexpr std::size_t kMaxPathBytes = 112U;
    static constexpr std::size_t kMaxNameBytes = 40U;
    static constexpr std::size_t kMaxPayloadBytes = 1536U;
    static constexpr std::uint32_t kCheckpointMagic = 0x464D4752U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    FileBrowserModel() noexcept;

    /// Navigates to an absolute directory path after validating traversal safety.
    [[nodiscard]] gbx::foundation::Status NavigateTo(std::string_view path) noexcept;
    /// Navigates to the parent directory; returns OutOfRange when already at '/'.
    [[nodiscard]] gbx::foundation::Status NavigateUp() noexcept
    {
        return (m_currentPath.view() == "/")
                   ? gbx::foundation::Status{gbx::foundation::StatusCode::OutOfRange}
                   : NavigateTo(
                         gbx::foundation::PathView{m_currentPath.view()}.parent_path().view());
    }
    /// Returns the normalized current working directory path.
    [[nodiscard]] std::string_view CurrentPath() const noexcept { return m_currentPath.view(); }
    /// Formats the current path as " > "-separated breadcrumbs into @p destination.
    [[nodiscard]] std::size_t FormatBreadcrumbs(std::span<char> destination) const noexcept;

    /// Returns the number of entries visible in the current directory.
    [[nodiscard]] std::size_t VisibleCount() const noexcept { return m_visibleCount; }
    /// Returns the sorted visible entry at @p index, or nullptr if out of range.
    [[nodiscard]] const FileEntry* VisibleEntryAt(std::size_t index) const noexcept
    {
        return (index < m_visibleCount) ? &m_entries[m_visibleIndices[index]] : nullptr;
    }

    /// Updates the sort mode and rebuilds the visible index table.
    void SetSortMode(SortMode mode) noexcept
    {
        m_sortMode = mode;
        RebuildVisible();
    }
    /// Returns the active directory sort mode.
    [[nodiscard]] SortMode CurrentSortMode() const noexcept { return m_sortMode; }

    /// Toggles the selection flag on @p entryPath.
    [[nodiscard]] gbx::foundation::Status ToggleSelection(std::string_view entryPath) noexcept;
    /// Clears selection flags on all entries.
    void ClearSelection() noexcept
    {
        for (std::size_t i = 0U; i < m_entryCount; ++i)
        {
            m_entries[i].selected = false;
        }
    }
    /// Returns the total number of selected entries across the tree.
    [[nodiscard]] std::size_t SelectedCount() const noexcept
    {
        std::size_t n = 0U;
        for (std::size_t i = 0U; i < m_entryCount; ++i)
        {
            n += m_entries[i].selected ? 1U : 0U;
        }
        return n;
    }

    /// Stages @p sourcePath on the clipboard for copying (read-only sources allowed).
    [[nodiscard]] gbx::foundation::Status StageCopy(std::string_view sourcePath) noexcept
    {
        return StageClipboard(sourcePath, ClipboardOp::Copy, false);
    }
    /// Stages @p sourcePath on the clipboard for moving (requires writable source).
    [[nodiscard]] gbx::foundation::Status StageMove(std::string_view sourcePath) noexcept
    {
        return StageClipboard(sourcePath, ClipboardOp::Move, true);
    }
    /// Returns the active clipboard operation.
    [[nodiscard]] ClipboardOp ActiveClipboardOp() const noexcept { return m_clipboardOp; }
    /// Returns the staged clipboard source path.
    [[nodiscard]] std::string_view ClipboardSourcePath() const noexcept
    {
        return m_clipboardPath.view();
    }
    /// Copies or moves the staged clipboard subtree into the current directory.
    [[nodiscard]] gbx::foundation::Status PasteIntoCurrent() noexcept;

    /// Deletes @p entryPath and any descendants (rejects read-only mounts and root mounts).
    [[nodiscard]] gbx::foundation::Status DeleteEntry(std::string_view entryPath) noexcept;
    /// Creates a new directory inside the current writable directory.
    [[nodiscard]] gbx::foundation::Status CreateDirectory(std::string_view name) noexcept;

    /// Serializes current path, sort mode, clipboard state, and selected paths into a checkpoint.
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Restores browser view state from a CRC-verified checkpoint envelope.
    [[nodiscard]] gbx::foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

private:
    static constexpr std::array<std::string_view, 5U> kRoots = {"/sd", "/flash", "/dev", "/sys",
                                                                "/srv"};

    [[nodiscard]] static gbx::foundation::Status
    ValidatePath(std::string_view raw, gbx::foundation::StaticString<kMaxPathBytes>& out) noexcept;
    [[nodiscard]] gbx::foundation::Status
    ResolveEntry(std::string_view raw, gbx::foundation::StaticString<kMaxPathBytes>& norm,
                 bool requireWritable) const noexcept;
    [[nodiscard]] gbx::foundation::Status
    StageClipboard(std::string_view sourcePath, ClipboardOp op, bool requireWritable) noexcept;
    void RebuildVisible() noexcept;
    [[nodiscard]] gbx::foundation::Status CopySubtree(std::string_view sourcePath,
                                                      std::string_view targetPath) noexcept;
    void RemoveRangeByPrefix(std::string_view prefix) noexcept
    {
        std::size_t out = 0U;
        for (std::size_t i = 0U; i < m_entryCount; ++i)
        {
            const std::string_view p = m_entries[i].path.view();
            const bool match =
                (p == prefix) ||
                (p.starts_with(prefix) && p.size() > prefix.size() && p[prefix.size()] == '/');
            if (!match)
            {
                m_entries[out++] = m_entries[i];
            }
        }
        m_entryCount = out;
    }
    void AddEntry(std::string_view path, FileKind kind, std::uint32_t sizeBytes) noexcept
    {
        if (m_entryCount >= kMaxEntries)
        {
            return;
        }
        FileEntry& slot = m_entries[m_entryCount];
        slot = FileEntry{};
        if (slot.path.assign(path) && slot.name.assign(gbx::foundation::PathView{path}.file_name()))
        {
            slot.kind = kind;
            slot.sizeBytes = sizeBytes;
            ++m_entryCount;
        }
    }
    [[nodiscard]] std::int32_t FindEntryIndex(std::string_view path) const noexcept
    {
        for (std::size_t i = 0U; i < m_entryCount; ++i)
        {
            if (m_entries[i].path.view() == path)
            {
                return static_cast<std::int32_t>(i);
            }
        }
        return -1;
    }

    std::array<FileEntry, kMaxEntries> m_entries{};
    std::array<std::size_t, kMaxEntries> m_visibleIndices{};
    std::size_t m_entryCount{0U};
    std::size_t m_visibleCount{0U};
    gbx::foundation::StaticString<kMaxPathBytes> m_currentPath{};
    gbx::foundation::StaticString<kMaxPathBytes> m_clipboardPath{};
    SortMode m_sortMode{SortMode::NameAsc};
    ClipboardOp m_clipboardOp{ClipboardOp::None};
};

} // namespace gbx::apps::file_manager
