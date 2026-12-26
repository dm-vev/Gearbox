/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: FileManager
 * File:   FileBrowserVfsPort.hpp
 *
 * Portable VFS port contract (`IFileSystemPort`), raw entry record, open
 * action classifier, and lexical path / sort helpers shared by FileManager.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`.
 *   - Rejects traversal (`..`, backslashes, relative paths) deterministically.
 *
 * Concurrency:
 *   - Stateless helpers; `IFileSystemPort` thread-safety defined by backend.
 */

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/FileManager/FileBrowserModel.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::file_manager
{

/// @brief Raw directory entry populated by a live VFS backend (`/sd`, `/flash`, `/dev`, ...).
struct VfsRawEntry
{
    foundation::StaticString<FileBrowserModel::kMaxNameBytes> name{}; ///< Entry basename only.
    FileKind kind{FileKind::RegularFile};                             ///< Entry node kind.
    std::uint32_t sizeBytes{0U};                                      ///< File size in bytes.
};

/// @brief Portable VFS port injected by Host simulator, `Api/Storage`, or World1 runtime.
class IFileSystemPort
{
public:
    virtual ~IFileSystemPort() noexcept = default;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ListDirectory(std::string_view dirPath, std::span<VfsRawEntry> outEntries) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<VfsRawEntry>
    Stat(std::string_view path) noexcept = 0;
    [[nodiscard]] virtual foundation::Status CreateDirectory(std::string_view path) noexcept = 0;
    [[nodiscard]] virtual foundation::Status Remove(std::string_view path) noexcept = 0;
    [[nodiscard]] virtual foundation::Status Rename(std::string_view srcPath,
                                                    std::string_view dstPath) noexcept = 0;
    [[nodiscard]] virtual foundation::Status CopyFile(std::string_view srcPath,
                                                      std::string_view dstPath,
                                                      std::span<std::uint8_t> scratch) noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadFile(std::string_view path, std::span<std::uint8_t> outBuffer) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    WriteFile(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;
};

/// @brief Result describing how the host shell should handle an `OpenSelected()` request.
enum class OpenActionKind : std::uint8_t
{
    EnteredDirectory = 0U,
    LaunchAppGbx = 1U,
    OpenBookReader = 2U,
    OpenMediaPlayer = 3U,
    OpenRomEmulator = 4U,
    OpenMapTrack = 5U,
    PreviewTextFile = 6U,
    InspectBinaryFile = 7U,
};

/// @brief Pure path, sort, and extension classification helpers for `FileBrowserLiveVfs`.
class FileBrowserVfsHelpers
{
public:
    [[nodiscard]] static bool IsReadOnly(std::string_view p) noexcept
    {
        const foundation::PathView pv{p};
        return pv.is_root() || pv.is_within_lexical_prefix(foundation::PathView{"/flash"}) ||
               pv.is_within_lexical_prefix(foundation::PathView{"/dev"}) ||
               pv.is_within_lexical_prefix(foundation::PathView{"/sys"}) ||
               pv.is_within_lexical_prefix(foundation::PathView{"/srv"});
    }

    [[nodiscard]] static foundation::Status
    ValidatePath(std::string_view raw,
                 foundation::StaticString<FileBrowserModel::kMaxPathBytes>& out) noexcept
    {
        if (raw.empty() || raw[0] != '/')
        {
            return foundation::Status{foundation::StatusCode::InvalidArgument};
        }
        if (raw.find("..") != std::string_view::npos || raw.find('\\') != std::string_view::npos)
        {
            return foundation::Status{foundation::StatusCode::AccessDenied};
        }
        return foundation::normalize_lexical_path(raw, out);
    }

    [[nodiscard]] static OpenActionKind ClassifyFile(std::string_view name) noexcept
    {
        if (HasExt(name, ".gbx"))
        {
            return OpenActionKind::LaunchAppGbx;
        }
        if (HasExt(name, ".txt") || HasExt(name, ".md") || HasExt(name, ".fb2") ||
            HasExt(name, ".epub"))
        {
            return OpenActionKind::OpenBookReader;
        }
        if (HasExt(name, ".mp3") || HasExt(name, ".wav") || HasExt(name, ".flac"))
        {
            return OpenActionKind::OpenMediaPlayer;
        }
        if (HasExt(name, ".gb") || HasExt(name, ".gbc") || HasExt(name, ".nes") ||
            HasExt(name, ".ch8") || HasExt(name, ".z3"))
        {
            return OpenActionKind::OpenRomEmulator;
        }
        if (HasExt(name, ".gpx") || HasExt(name, ".gbt"))
        {
            return OpenActionKind::OpenMapTrack;
        }
        if (HasExt(name, ".json") || HasExt(name, ".log") || HasExt(name, ".vcf") ||
            HasExt(name, ".ics"))
        {
            return OpenActionKind::PreviewTextFile;
        }
        return OpenActionKind::InspectBinaryFile;
    }

    [[nodiscard]] static bool ComesBefore(const FileEntry& a, const FileEntry& b,
                                          SortMode mode) noexcept
    {
        const bool da = (a.kind == FileKind::Directory);
        const bool db = (b.kind == FileKind::Directory);
        if (mode != SortMode::KindAsc && da != db)
        {
            return da;
        }
        if (mode == SortMode::SizeDesc && a.sizeBytes != b.sizeBytes)
        {
            return a.sizeBytes > b.sizeBytes;
        }
        if (mode == SortMode::KindAsc && a.kind != b.kind)
        {
            return static_cast<std::uint8_t>(a.kind) < static_cast<std::uint8_t>(b.kind);
        }
        const std::size_t n = std::min(a.name.size(), b.name.size());
        for (std::size_t i = 0U; i < n; ++i)
        {
            const char ca = foundation::AsciiText::ToLower(a.name.view()[i]);
            const char cb = foundation::AsciiText::ToLower(b.name.view()[i]);
            if (ca != cb)
            {
                return (mode == SortMode::NameDesc) ? (ca > cb) : (ca < cb);
            }
        }
        return (mode == SortMode::NameDesc) ? (a.name.size() > b.name.size())
                                            : (a.name.size() < b.name.size());
    }

private:
    [[nodiscard]] static bool HasExt(std::string_view name, std::string_view ext) noexcept
    {
        return name.size() >= ext.size() &&
               foundation::AsciiText::EqualsIgnoreCase(name.substr(name.size() - ext.size()), ext);
    }
};

} // namespace gbx::apps::file_manager
