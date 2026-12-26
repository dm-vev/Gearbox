/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   FileBrowserCheckpoint.cpp
 *
 * Implements strict VFS path validation and CRC-sealed checkpoint encoding and
 * decoding for FileBrowserModel, rejecting dot-segments and unknown roots.
 */

#include "gbx/Applications/FileManager/FileBrowserModel.hpp"

#include <array>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/PathView.hpp"

namespace gbx::apps::file_manager
{
using namespace gbx::foundation;

Status FileBrowserModel::ValidatePath(std::string_view raw,
                                      StaticString<kMaxPathBytes>& out) noexcept
{
    const PathView pv{raw};
    if (raw.empty() || !pv.is_absolute() || raw.size() > kMaxPathBytes ||
        raw.find("//") != std::string_view::npos)
    {
        return Status{StatusCode::InvalidArgument};
    }
    // Reject dot-segments and invalid characters early to block directory traversal attempts.
    if (pv.has_invalid_characters() || pv.has_dot_segments())
    {
        return Status{StatusCode::AccessDenied};
    }
    std::string_view t = raw;
    while (t.size() > 1U && t.back() == '/')
    {
        t.remove_suffix(1U);
    }
    constexpr std::array<std::string_view, 5U> kValidRoots = {"/sd", "/flash", "/dev", "/sys",
                                                              "/srv"};
    bool ok = (t == "/");
    for (const auto root : kValidRoots)
    {
        ok = ok || PathView{t}.is_within_lexical_prefix(PathView{root});
    }
    if (!ok)
    {
        return Status{StatusCode::NotFound};
    }
    return out.assign(t) ? Status::ok() : Status{StatusCode::PathTooLong};
}

Expected<std::size_t>
FileBrowserModel::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter w{payload};
    bool ok = w.WriteLengthPrefixedString(m_currentPath.view()).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_sortMode)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_clipboardOp)).is_ok() &&
              w.WriteLengthPrefixedString(m_clipboardPath.view()).is_ok() &&
              w.WriteU16(static_cast<std::uint16_t>(SelectedCount())).is_ok();
    for (std::size_t i = 0U; i < m_entryCount && ok; ++i)
    {
        if (m_entries[i].selected)
        {
            ok = w.WriteLengthPrefixedString(m_entries[i].path.view()).is_ok();
        }
    }
    if (!ok)
    {
        return unexpected(w.GetStatus());
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion, w.WrittenSpan(),
                                    destination);
}

Status FileBrowserModel::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto p =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelopeBytes);
    if (!p.has_value())
    {
        return p.error();
    }
    BinaryReader r{p.value()};
    const auto cur = r.ReadLengthPrefixedString();
    const auto sort = r.ReadU8();
    const auto clipOp = r.ReadU8();
    const auto clip = r.ReadLengthPrefixedString();
    const auto selN = r.ReadU16();
    if (!cur || !sort || !clipOp || !clip || !selN)
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    StaticString<kMaxPathBytes> nextPath{}, nextClip{};
    if (!ValidatePath(cur.value(), nextPath).is_ok() || sort.value() > 3U || clipOp.value() > 2U ||
        selN.value() > kMaxEntries ||
        (clipOp.value() != 0U && !ValidatePath(clip.value(), nextClip).is_ok()))
    {
        return Status{StatusCode::MalformedPayload};
    }
    std::array<std::int32_t, kMaxEntries> selIdx{};
    for (std::uint16_t i = 0U; i < selN.value(); ++i)
    {
        const auto sp = r.ReadLengthPrefixedString();
        if (!sp.has_value())
        {
            return Status{StatusCode::CheckpointCorrupt};
        }
        selIdx[i] = FindEntryIndex(sp.value());
    }
    if (!r.IsAtEnd())
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    // Mutate member state only after every path and index in the checkpoint has been validated.
    m_currentPath = nextPath;
    m_sortMode = static_cast<SortMode>(sort.value());
    m_clipboardOp = static_cast<ClipboardOp>(clipOp.value());
    m_clipboardPath = nextClip;
    ClearSelection();
    for (std::uint16_t i = 0U; i < selN.value(); ++i)
    {
        if (selIdx[i] >= 0)
        {
            m_entries[static_cast<std::size_t>(selIdx[i])].selected = true;
        }
    }
    RebuildVisible();
    return Status::ok();
}

} // namespace gbx::apps::file_manager
