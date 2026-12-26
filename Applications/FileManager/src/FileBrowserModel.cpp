/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   FileBrowserModel.cpp
 *
 * Implements FileBrowserModel directory navigation, sorting, clipboard
 * copy/move subtree operations, and read-only mount enforcement.
 */

#include "gbx/Applications/FileManager/FileBrowserModel.hpp"

#include <algorithm>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/PathView.hpp"

namespace gbx::apps::file_manager
{
namespace
{
using namespace gbx::foundation;

struct SeedEntry
{
    std::string_view path;
    FileKind kind;
    std::uint32_t sizeBytes;
};

constexpr std::array<SeedEntry, 11U> kSeeds = {{
    {"/sd/apps", FileKind::Directory, 0U},
    {"/sd/notes", FileKind::Directory, 0U},
    {"/sd/books", FileKind::Directory, 0U},
    {"/sd/README.md", FileKind::RegularFile, 1280U},
    {"/sd/notes/todo.md", FileKind::RegularFile, 256U},
    {"/sd/apps/launcher.gbx", FileKind::RegularFile, 49152U},
    {"/flash/kernel.bin", FileKind::RegularFile, 524288U},
    {"/dev/lora0", FileKind::Device, 0U},
    {"/dev/gps0", FileKind::Device, 0U},
    {"/sys/version", FileKind::RegularFile, 64U},
    {"/srv/meshd", FileKind::Device, 0U},
}};

[[nodiscard]] bool IsReadOnly(std::string_view p) noexcept
{
    const PathView pv{p};
    return pv.is_root() || pv.is_within_lexical_prefix(PathView{"/flash"}) ||
           pv.is_within_lexical_prefix(PathView{"/dev"}) ||
           pv.is_within_lexical_prefix(PathView{"/sys"});
}

[[nodiscard]] bool IsSameOrChild(std::string_view parent, std::string_view target) noexcept
{
    return target == parent || (target.starts_with(parent) && target.size() > parent.size() &&
                                target[parent.size()] == '/');
}

[[nodiscard]] int CmpNoCase(std::string_view a, std::string_view b) noexcept
{
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0U; i < n; ++i)
    {
        const char ca = AsciiText::ToLower(a[i]);
        const char cb = AsciiText::ToLower(b[i]);
        if (ca != cb)
        {
            return (ca < cb) ? -1 : 1;
        }
    }
    return (a.size() == b.size()) ? 0 : ((a.size() < b.size()) ? -1 : 1);
}

[[nodiscard]] bool ComesBefore(const FileEntry& a, const FileEntry& b, SortMode mode) noexcept
{
    const bool da = (a.kind == FileKind::Directory);
    const bool db = (b.kind == FileKind::Directory);
    if (mode != SortMode::KindAsc && da != db)
    {
        return da;
    }
    if (mode == SortMode::NameDesc)
    {
        return CmpNoCase(a.name.view(), b.name.view()) > 0;
    }
    if (mode == SortMode::SizeDesc && a.sizeBytes != b.sizeBytes)
    {
        return a.sizeBytes > b.sizeBytes;
    }
    if (mode == SortMode::KindAsc && a.kind != b.kind)
    {
        return static_cast<std::uint8_t>(a.kind) < static_cast<std::uint8_t>(b.kind);
    }
    return CmpNoCase(a.name.view(), b.name.view()) < 0;
}
} // namespace

FileBrowserModel::FileBrowserModel() noexcept
{
    for (auto r : kRoots)
    {
        AddEntry(r, FileKind::Directory, 0U);
    }
    for (const auto& s : kSeeds)
    {
        AddEntry(s.path, s.kind, s.sizeBytes);
    }
    (void)m_currentPath.assign("/sd");
    RebuildVisible();
}

Status FileBrowserModel::ResolveEntry(std::string_view raw, StaticString<kMaxPathBytes>& norm,
                                      bool requireWritable) const noexcept
{
    if (const Status st = ValidatePath(raw, norm); !st.is_ok())
    {
        return st;
    }
    const bool isRoot = std::find(kRoots.begin(), kRoots.end(), norm.view()) != kRoots.end();
    if (requireWritable && (IsReadOnly(norm.view()) || isRoot))
    {
        return Status{StatusCode::ReadOnlyFileSystem};
    }
    return (FindEntryIndex(norm.view()) < 0) ? Status{StatusCode::NotFound} : Status::ok();
}

Status FileBrowserModel::NavigateTo(std::string_view path) noexcept
{
    StaticString<kMaxPathBytes> norm{};
    if (const Status st = ValidatePath(path, norm); !st.is_ok())
    {
        return st;
    }
    if (norm.view() != "/")
    {
        const std::int32_t idx = FindEntryIndex(norm.view());
        if (idx < 0 || m_entries[static_cast<std::size_t>(idx)].kind != FileKind::Directory)
        {
            return Status{(idx < 0) ? StatusCode::NotFound : StatusCode::NotDirectory};
        }
    }
    m_currentPath = norm;
    RebuildVisible();
    return Status::ok();
}

std::size_t FileBrowserModel::FormatBreadcrumbs(std::span<char> destination) const noexcept
{
    if (destination.empty())
    {
        return 0U;
    }
    StaticString<kMaxPathBytes * 2U> built{"/"};
    for (const std::string_view seg : PathView{m_currentPath.view()})
    {
        if (!built.append(" > ") || !built.append(seg))
        {
            break;
        }
    }
    const std::size_t len = std::min(built.size(), destination.size() - 1U);
    std::copy_n(built.view().data(), len, destination.data());
    destination[len] = '\0';
    return len;
}

Status FileBrowserModel::ToggleSelection(std::string_view entryPath) noexcept
{
    StaticString<kMaxPathBytes> norm{};
    if (const Status st = ResolveEntry(entryPath, norm, false); !st.is_ok())
    {
        return st;
    }
    bool& sel = m_entries[static_cast<std::size_t>(FindEntryIndex(norm.view()))].selected;
    sel = !sel;
    return Status::ok();
}

Status FileBrowserModel::StageClipboard(std::string_view sourcePath, ClipboardOp op,
                                        bool requireWritable) noexcept
{
    StaticString<kMaxPathBytes> norm{};
    if (const Status st = ResolveEntry(sourcePath, norm, requireWritable); !st.is_ok())
    {
        return st;
    }
    m_clipboardPath = norm;
    m_clipboardOp = op;
    return Status::ok();
}

Status FileBrowserModel::PasteIntoCurrent() noexcept
{
    if (m_clipboardOp == ClipboardOp::None)
    {
        return Status{StatusCode::InvalidState};
    }
    if (IsReadOnly(m_currentPath.view()))
    {
        return Status{StatusCode::ReadOnlyFileSystem};
    }
    const std::string_view src = m_clipboardPath.view();
    if (FindEntryIndex(src) < 0)
    {
        return Status{StatusCode::NotFound};
    }
    StaticString<kMaxPathBytes> target{};
    if (const Status st =
            join_single_path_component(m_currentPath.view(), PathView{src}.file_name(), target);
        !st.is_ok())
    {
        return st;
    }
    // Prevent pasting a directory into itself or one of its own descendants.
    const bool selfTarget = IsSameOrChild(src, target.view());
    if (selfTarget || FindEntryIndex(target.view()) >= 0)
    {
        return Status{selfTarget ? StatusCode::InvalidArgument : StatusCode::AlreadyExists};
    }
    if (const Status st = CopySubtree(src, target.view()); !st.is_ok())
    {
        return st;
    }
    if (m_clipboardOp == ClipboardOp::Move)
    {
        RemoveRangeByPrefix(src);
        m_clipboardOp = ClipboardOp::None;
        m_clipboardPath.clear();
    }
    RebuildVisible();
    return Status::ok();
}

Status FileBrowserModel::DeleteEntry(std::string_view entryPath) noexcept
{
    StaticString<kMaxPathBytes> norm{};
    if (const Status st = ResolveEntry(entryPath, norm, true); !st.is_ok())
    {
        return st;
    }
    RemoveRangeByPrefix(norm.view());
    if (IsSameOrChild(norm.view(), m_clipboardPath.view()))
    {
        m_clipboardOp = ClipboardOp::None;
        m_clipboardPath.clear();
    }
    if (IsSameOrChild(norm.view(), m_currentPath.view()))
    {
        (void)m_currentPath.assign(PathView{norm.view()}.parent_path().view());
    }
    RebuildVisible();
    return Status::ok();
}

Status FileBrowserModel::CreateDirectory(std::string_view name) noexcept
{
    if (IsReadOnly(m_currentPath.view()))
    {
        return Status{StatusCode::ReadOnlyFileSystem};
    }
    StaticString<kMaxPathBytes> full{};
    if (name.size() > kMaxNameBytes ||
        !join_single_path_component(m_currentPath.view(), name, full).is_ok())
    {
        return Status{StatusCode::InvalidArgument};
    }
    if (FindEntryIndex(full.view()) >= 0 || m_entryCount >= kMaxEntries)
    {
        return Status{(m_entryCount >= kMaxEntries) ? StatusCode::NoSpaceLeft
                                                    : StatusCode::AlreadyExists};
    }
    AddEntry(full.view(), FileKind::Directory, 0U);
    RebuildVisible();
    return Status::ok();
}

void FileBrowserModel::RebuildVisible() noexcept
{
    m_visibleCount = 0U;
    for (std::size_t i = 0U; i < m_entryCount; ++i)
    {
        if (m_entries[i].path.view() == "/" ||
            PathView{m_entries[i].path.view()}.parent_path().view() != m_currentPath.view())
        {
            continue;
        }
        std::size_t pos = m_visibleCount++;
        while (pos > 0U &&
               ComesBefore(m_entries[i], m_entries[m_visibleIndices[pos - 1U]], m_sortMode))
        {
            m_visibleIndices[pos] = m_visibleIndices[pos - 1U];
            --pos;
        }
        m_visibleIndices[pos] = i;
    }
}

Status FileBrowserModel::CopySubtree(std::string_view sourcePath,
                                     std::string_view targetPath) noexcept
{
    const std::size_t snap = m_entryCount;
    std::size_t need = 0U;
    for (std::size_t i = 0U; i < snap; ++i)
    {
        need += IsSameOrChild(sourcePath, m_entries[i].path.view()) ? 1U : 0U;
    }
    if (need > (kMaxEntries - m_entryCount))
    {
        return Status{StatusCode::NoSpaceLeft};
    }
    for (std::size_t i = 0U; i < snap; ++i)
    {
        const std::string_view ep = m_entries[i].path.view();
        if (!IsSameOrChild(sourcePath, ep))
        {
            continue;
        }
        StaticString<kMaxPathBytes> target{};
        // Roll back all newly appended entries if any descendant path overflows kMaxPathBytes.
        if (!target.assign(targetPath) || !target.append(ep.substr(sourcePath.size())))
        {
            m_entryCount = snap;
            return Status{StatusCode::PathTooLong};
        }
        AddEntry(target.view(), m_entries[i].kind, m_entries[i].sizeBytes);
    }
    return Status::ok();
}
} // namespace gbx::apps::file_manager
