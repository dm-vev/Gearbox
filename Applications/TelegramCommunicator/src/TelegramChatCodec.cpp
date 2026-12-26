/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   TelegramChatCodec.cpp
 *
 * Two-phase sealed checkpoint serialization/deserialization for
 * `TelegramChatController` (folders, dialogs, drafts, messages, media meta).
 */
#include "gbx/Applications/TelegramCommunicator/TelegramChatController.hpp"

#include <array>
#include <cstdint>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::telegram_communicator
{
using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::CheckpointEnvelope;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

namespace
{

template <typename T> [[nodiscard]] bool ReadVal(Expected<T> v, T& out) noexcept
{
    if (!v.has_value())
    {
        return false;
    }
    out = v.value();
    return true;
}

[[nodiscard]] bool WriteStr(BinaryWriter& w, std::string_view s) noexcept
{
    return w.WriteLengthPrefixedString(s).is_ok();
}

template <std::size_t Cap>
[[nodiscard]] bool ReadStr(BinaryReader& r, foundation::StaticString<Cap>& out, bool apply) noexcept
{
    std::string_view sv{};
    if (!ReadVal(r.ReadLengthPrefixedString(), sv) || sv.size() > Cap)
    {
        return false;
    }
    return !apply || out.assign(sv);
}

[[nodiscard]] bool WriteFolder(BinaryWriter& w, const TelegramFolder& f) noexcept
{
    return w.WriteU16(f.folderId).is_ok() && w.WriteU8(f.muted ? 1U : 0U).is_ok() &&
           WriteStr(w, f.title.view());
}

[[nodiscard]] bool WriteDialog(BinaryWriter& w, const TelegramDialog& d) noexcept
{
    const std::uint8_t flags = static_cast<std::uint8_t>(
        (d.pinned ? 1U : 0U) | (d.muted ? 2U : 0U) | (d.hasQueuedOutbox ? 4U : 0U));
    return w.WriteU64(static_cast<std::uint64_t>(d.dialogId)).is_ok() &&
           w.WriteU16(d.folderId).is_ok() && w.WriteU8(static_cast<std::uint8_t>(d.kind)).is_ok() &&
           w.WriteU16(d.unreadCount).is_ok() && w.WriteU8(flags).is_ok() &&
           WriteStr(w, d.title.view()) && WriteStr(w, d.lastPreview.view());
}

[[nodiscard]] bool WriteDraft(BinaryWriter& w, const TelegramDraftSlot& dr) noexcept
{
    return w.WriteU64(static_cast<std::uint64_t>(dr.dialogId)).is_ok() &&
           w.WriteU64(static_cast<std::uint64_t>(dr.replyToMessageId)).is_ok() &&
           WriteStr(w, dr.text.view());
}

[[nodiscard]] bool WriteMessage(BinaryWriter& w, const TelegramMessage& m) noexcept
{
    const std::uint8_t flags = static_cast<std::uint8_t>(
        (m.outgoing ? 1U : 0U) | (m.queuedOutbox ? 2U : 0U) | (m.hasMedia ? 4U : 0U));
    const bool ok = w.WriteU64(static_cast<std::uint64_t>(m.messageId)).is_ok() &&
                    w.WriteU64(static_cast<std::uint64_t>(m.dialogId)).is_ok() &&
                    w.WriteU64(static_cast<std::uint64_t>(m.replyToMessageId)).is_ok() &&
                    w.WriteU8(flags).is_ok() &&
                    w.WriteU8(static_cast<std::uint8_t>(m.receipt)).is_ok() &&
                    WriteStr(w, m.sender.view()) && WriteStr(w, m.text.view());
    if (!ok || !m.hasMedia)
    {
        return ok;
    }
    return w.WriteU64(m.media.fileId).is_ok() && w.WriteU16(m.media.width).is_ok() &&
           w.WriteU16(m.media.height).is_ok() && w.WriteU32(m.media.encodedBytes).is_ok() &&
           w.WriteU8(m.media.cachedOnSd ? 1U : 0U).is_ok();
}

[[nodiscard]] bool ReadFolder(BinaryReader& r, TelegramFolder& f, bool apply) noexcept
{
    std::uint16_t fid = 0U;
    std::uint8_t muted = 0U;
    if (!ReadVal(r.ReadU16(), fid) || !ReadVal(r.ReadU8(), muted) || muted > 1U ||
        !ReadStr(r, f.title, apply))
    {
        return false;
    }
    if (apply)
    {
        f.folderId = fid;
        f.muted = (muted != 0U);
    }
    return true;
}

[[nodiscard]] bool ReadDialog(BinaryReader& r, TelegramDialog& d, bool apply) noexcept
{
    std::uint64_t id = 0ULL;
    std::uint16_t fid = 0U;
    std::uint8_t kind = 0U;
    std::uint16_t unread = 0U;
    std::uint8_t flags = 0U;
    if (!ReadVal(r.ReadU64(), id) || !ReadVal(r.ReadU16(), fid) || !ReadVal(r.ReadU8(), kind) ||
        kind > static_cast<std::uint8_t>(DialogKind::SavedMessages) ||
        !ReadVal(r.ReadU16(), unread) || !ReadVal(r.ReadU8(), flags) || flags > 7U ||
        !ReadStr(r, d.title, apply) || !ReadStr(r, d.lastPreview, apply))
    {
        return false;
    }
    if (apply)
    {
        d.dialogId = static_cast<std::int64_t>(id);
        d.folderId = fid;
        d.kind = static_cast<DialogKind>(kind);
        d.unreadCount = unread;
        d.pinned = (flags & 1U) != 0U;
        d.muted = (flags & 2U) != 0U;
        d.hasQueuedOutbox = (flags & 4U) != 0U;
    }
    return true;
}

[[nodiscard]] bool ReadDraft(BinaryReader& r, TelegramDraftSlot& dr, bool apply) noexcept
{
    std::uint64_t did = 0ULL;
    std::uint64_t reply = 0ULL;
    if (!ReadVal(r.ReadU64(), did) || !ReadVal(r.ReadU64(), reply) || !ReadStr(r, dr.text, apply))
    {
        return false;
    }
    if (apply)
    {
        dr.dialogId = static_cast<std::int64_t>(did);
        dr.replyToMessageId = static_cast<std::int64_t>(reply);
    }
    return true;
}

[[nodiscard]] bool ReadMedia(BinaryReader& r, MediaPreviewMeta& m, bool apply) noexcept
{
    std::uint64_t fid = 0ULL;
    std::uint16_t w = 0U;
    std::uint16_t h = 0U;
    std::uint32_t bytes = 0U;
    std::uint8_t cached = 0U;
    if (!ReadVal(r.ReadU64(), fid) || !ReadVal(r.ReadU16(), w) || !ReadVal(r.ReadU16(), h) ||
        !ReadVal(r.ReadU32(), bytes) || !ReadVal(r.ReadU8(), cached) || cached > 1U)
    {
        return false;
    }
    const MediaPreviewMeta candidate{fid, w, h, bytes, cached != 0U};
    if (!candidate.IsValidRgb565())
    {
        return false;
    }
    if (apply)
    {
        m = candidate;
    }
    return true;
}

[[nodiscard]] bool ReadMessage(BinaryReader& r, TelegramMessage& m, bool apply) noexcept
{
    std::uint64_t mid = 0ULL;
    std::uint64_t did = 0ULL;
    std::uint64_t reply = 0ULL;
    std::uint8_t flags = 0U;
    std::uint8_t rcpt = 0U;
    if (!ReadVal(r.ReadU64(), mid) || !ReadVal(r.ReadU64(), did) || !ReadVal(r.ReadU64(), reply) ||
        !ReadVal(r.ReadU8(), flags) || flags > 7U || !ReadVal(r.ReadU8(), rcpt) ||
        rcpt > static_cast<std::uint8_t>(DeliveryReceipt::Failed) || !ReadStr(r, m.sender, apply) ||
        !ReadStr(r, m.text, apply))
    {
        return false;
    }
    const bool hasMedia = (flags & 4U) != 0U;
    MediaPreviewMeta media{};
    if (hasMedia && !ReadMedia(r, media, apply))
    {
        return false;
    }
    if (apply)
    {
        m.messageId = static_cast<std::int64_t>(mid);
        m.dialogId = static_cast<std::int64_t>(did);
        m.replyToMessageId = static_cast<std::int64_t>(reply);
        m.outgoing = (flags & 1U) != 0U;
        m.queuedOutbox = (flags & 2U) != 0U;
        m.hasMedia = hasMedia;
        m.receipt = static_cast<DeliveryReceipt>(rcpt);
        m.media = media;
    }
    return true;
}

} // namespace

Status TelegramChatController::WritePayload(BinaryWriter& w) const noexcept
{
    bool ok = w.WriteU16(m_activeFolderId).is_ok() &&
              w.WriteU64(static_cast<std::uint64_t>(m_activeDialogId)).is_ok() &&
              w.WriteU64(static_cast<std::uint64_t>(m_nextMessageId)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_folderCount)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_dialogCount)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_draftCount)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_messageCount)).is_ok();
    for (std::size_t i = 0U; ok && i < m_folderCount; ++i)
    {
        ok = WriteFolder(w, m_folders[i]);
    }
    for (std::size_t i = 0U; ok && i < m_dialogCount; ++i)
    {
        ok = WriteDialog(w, m_dialogs[i]);
    }
    for (std::size_t i = 0U; ok && i < m_draftCount; ++i)
    {
        ok = WriteDraft(w, m_drafts[i]);
    }
    for (std::size_t i = 0U; ok && i < m_messageCount; ++i)
    {
        ok = WriteMessage(w, m_messages[i]);
    }
    return ok ? Status::ok() : w.GetStatus();
}

Status TelegramChatController::DecodePayload(std::span<const std::uint8_t> payload,
                                             bool apply) noexcept
{
    BinaryReader r{payload};
    std::uint16_t activeFolder = 0U;
    std::uint64_t activeDialog = 0ULL;
    std::uint64_t nextMsgId = 1ULL;
    std::uint8_t nf = 0U;
    std::uint8_t nd = 0U;
    std::uint8_t ndr = 0U;
    std::uint8_t nm = 0U;
    if (!ReadVal(r.ReadU16(), activeFolder) || !ReadVal(r.ReadU64(), activeDialog) ||
        !ReadVal(r.ReadU64(), nextMsgId) || !ReadVal(r.ReadU8(), nf) || !ReadVal(r.ReadU8(), nd) ||
        !ReadVal(r.ReadU8(), ndr) || !ReadVal(r.ReadU8(), nm) || nf > kMaxFolders ||
        nd > kMaxDialogs || ndr > kMaxDrafts || nm > kMaxMessages)
    {
        return StatusCode::CheckpointCorrupt;
    }
    if (apply)
    {
        Reset();
    }
    TelegramFolder dummyF{};
    TelegramDialog dummyD{};
    TelegramDraftSlot dummyDr{};
    TelegramMessage dummyM{};
    for (std::size_t i = 0U; i < nf; ++i)
    {
        if (!ReadFolder(r, apply ? m_folders[i] : dummyF, apply))
        {
            return StatusCode::CheckpointCorrupt;
        }
    }
    for (std::size_t i = 0U; i < nd; ++i)
    {
        if (!ReadDialog(r, apply ? m_dialogs[i] : dummyD, apply))
        {
            return StatusCode::CheckpointCorrupt;
        }
    }
    for (std::size_t i = 0U; i < ndr; ++i)
    {
        if (!ReadDraft(r, apply ? m_drafts[i] : dummyDr, apply))
        {
            return StatusCode::CheckpointCorrupt;
        }
    }
    for (std::size_t i = 0U; i < nm; ++i)
    {
        if (!ReadMessage(r, apply ? m_messages[i] : dummyM, apply))
        {
            return StatusCode::CheckpointCorrupt;
        }
    }
    if (!r.IsAtEnd())
    {
        return StatusCode::CheckpointCorrupt;
    }
    if (apply)
    {
        m_folderCount = nf;
        m_dialogCount = nd;
        m_draftCount = ndr;
        m_messageCount = nm;
        m_activeFolderId = activeFolder;
        m_activeDialogId = static_cast<std::int64_t>(activeDialog);
        m_nextMessageId = static_cast<std::int64_t>(nextMsgId);
        RefreshOutboxFlags();
    }
    return Status::ok();
}

Expected<std::size_t>
TelegramChatController::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxCheckpointPayloadBytes> scratch{};
    BinaryWriter w{scratch};
    if (const Status st = WritePayload(w); !st.is_ok())
    {
        return unexpected(st);
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointVersion, w.WrittenSpan(),
                                    destination);
}

Status TelegramChatController::LoadCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointVersion, envelopeBytes);
    if (!payload.has_value())
    {
        return payload.error();
    }
    if (const Status checkSt = DecodePayload(payload.value(), false); !checkSt.is_ok())
    {
        return checkSt;
    }
    return DecodePayload(payload.value(), true);
}

} // namespace gbx::apps::telegram_communicator
