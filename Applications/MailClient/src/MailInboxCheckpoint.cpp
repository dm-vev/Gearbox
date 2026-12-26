/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   MailInboxCheckpoint.cpp
 *
 * Implements CRC-sealed checkpoint serialization and two-phase (validate then
 * apply) decoding for MailInboxModel, rejecting unknown flag bits and corrupt
 * envelopes without mutating live inbox state.
 */

#include "gbx/Applications/MailClient/MailInboxModel.hpp"

#include <array>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::mail_client
{
using namespace gbx::foundation;
namespace
{
constexpr std::uint8_t kValidFlags = static_cast<std::uint8_t>(MailFlag::Read) |
                                     static_cast<std::uint8_t>(MailFlag::Starred) |
                                     static_cast<std::uint8_t>(MailFlag::Flagged);
[[nodiscard]] bool IsValidFolder(std::uint8_t raw) noexcept
{
    return raw <= static_cast<std::uint8_t>(MailFolder::Archive);
}
template <std::size_t Cap>
[[nodiscard]] bool ReadStr(BinaryReader& r, StaticString<Cap>& out, bool apply) noexcept
{
    const auto s = r.ReadLengthPrefixedString();
    return s.has_value() && s.value().size() <= Cap && (!apply || out.assign(s.value()));
}

[[nodiscard]] bool WriteMsg(BinaryWriter& w, const MailMessage& m) noexcept
{
    return w.WriteU32(m.id).is_ok() && w.WriteU8(static_cast<std::uint8_t>(m.folder)).is_ok() &&
           w.WriteU8(m.flags).is_ok() && w.WriteU64(m.timestampMs).is_ok() &&
           w.WriteLengthPrefixedString(m.sender.view()).is_ok() &&
           w.WriteLengthPrefixedString(m.recipient.view()).is_ok() &&
           w.WriteLengthPrefixedString(m.subject.view()).is_ok() &&
           w.WriteLengthPrefixedString(m.snippet.view()).is_ok();
}

[[nodiscard]] bool ReadMsg(BinaryReader& r, MailMessage& out, bool apply) noexcept
{
    const auto id = r.ReadU32();
    const auto folder = r.ReadU8();
    const auto flags = r.ReadU8();
    const auto ts = r.ReadU64();
    if (!id.has_value() || !folder.has_value() || !flags.has_value() || !ts.has_value() ||
        id.value() == 0U || !IsValidFolder(folder.value()) ||
        (flags.value() & static_cast<std::uint8_t>(~kValidFlags)) != 0U)
    {
        return false;
    }
    if (apply)
    {
        out.id = id.value();
        out.folder = static_cast<MailFolder>(folder.value());
        out.flags = flags.value();
        out.timestampMs = ts.value();
    }
    return ReadStr(r, out.sender, apply) && ReadStr(r, out.recipient, apply) &&
           ReadStr(r, out.subject, apply) && ReadStr(r, out.snippet, apply);
}

[[nodiscard]] bool WriteQueued(BinaryWriter& w, const QueuedMail& q) noexcept
{
    return w.WriteU32(q.queueId).is_ok() && w.WriteU64(q.queuedAtMs).is_ok() &&
           w.WriteLengthPrefixedString(q.recipient.view()).is_ok() &&
           w.WriteLengthPrefixedString(q.subject.view()).is_ok() &&
           w.WriteLengthPrefixedString(q.body.view()).is_ok();
}

[[nodiscard]] bool ReadQueued(BinaryReader& r, QueuedMail& out, bool apply) noexcept
{
    const auto id = r.ReadU32();
    const auto ts = r.ReadU64();
    if (!id.has_value() || !ts.has_value() || id.value() == 0U)
    {
        return false;
    }
    if (apply)
    {
        out.queueId = id.value();
        out.queuedAtMs = ts.value();
    }
    return ReadStr(r, out.recipient, apply) && ReadStr(r, out.subject, apply) &&
           ReadStr(r, out.body, apply);
}
} // namespace

Expected<std::size_t>
MailInboxModel::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter w{payload};
    bool ok = w.WriteU32(m_nextMessageId).is_ok() && w.WriteU32(m_nextQueueId).is_ok() &&
              w.WriteU16(static_cast<std::uint16_t>(m_messageCount)).is_ok();
    for (std::size_t i = 0U; i < m_messageCount && ok; ++i)
    {
        ok = WriteMsg(w, m_messages[i]);
    }
    ok = ok && w.WriteU8(m_draft.active ? 1U : 0U).is_ok() &&
         w.WriteLengthPrefixedString(m_draft.recipient.view()).is_ok() &&
         w.WriteLengthPrefixedString(m_draft.subject.view()).is_ok() &&
         w.WriteLengthPrefixedString(m_draft.body.view()).is_ok() &&
         w.WriteU16(static_cast<std::uint16_t>(m_outboxCount)).is_ok();
    for (std::size_t i = 0U; i < m_outboxCount && ok; ++i)
    {
        ok = WriteQueued(w, m_outbox[i]);
    }
    if (!ok)
    {
        return unexpected(w.GetStatus().is_ok() ? Status{StatusCode::BufferTooSmall}
                                                : w.GetStatus());
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion, w.WrittenSpan(),
                                    destination);
}

Status MailInboxModel::DecodePayload(std::span<const std::uint8_t> payload, bool apply) noexcept
{
    BinaryReader r{payload};
    const auto nextMsg = r.ReadU32();
    const auto nextQ = r.ReadU32();
    const auto msgCount = r.ReadU16();
    if (!nextMsg.has_value() || !nextQ.has_value() || !msgCount.has_value() ||
        nextMsg.value() == 0U || nextQ.value() == 0U || msgCount.value() > kMaxMessages)
    {
        return StatusCode::MalformedPayload;
    }
    if (apply)
    {
        m_nextMessageId = nextMsg.value();
        m_nextQueueId = nextQ.value();
        m_messageCount = msgCount.value();
    }
    MailMessage sMsg{};
    for (std::size_t i = 0U; i < msgCount.value(); ++i)
    {
        if (!ReadMsg(r, apply ? m_messages[i] : sMsg, apply))
        {
            return StatusCode::MalformedPayload;
        }
    }
    const auto active = r.ReadU8();
    MailDraft sDraft{};
    MailDraft& d = apply ? m_draft : sDraft;
    if (!active.has_value() || active.value() > 1U || !ReadStr(r, d.recipient, apply) ||
        !ReadStr(r, d.subject, apply) || !ReadStr(r, d.body, apply))
    {
        return StatusCode::MalformedPayload;
    }
    d.active = apply ? (active.value() == 1U) : d.active;
    const auto qCount = r.ReadU16();
    if (!qCount.has_value() || qCount.value() > kMaxQueued)
    {
        return StatusCode::MalformedPayload;
    }
    m_outboxCount = apply ? qCount.value() : m_outboxCount;
    QueuedMail sQ{};
    for (std::size_t i = 0U; i < qCount.value(); ++i)
    {
        if (!ReadQueued(r, apply ? m_outbox[i] : sQ, apply))
        {
            return StatusCode::MalformedPayload;
        }
    }
    return r.IsAtEnd() ? Status::ok() : StatusCode::MalformedPayload;
}

Status MailInboxModel::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    if (!payload.has_value())
    {
        return payload.error();
    }
    // Two-phase decode: validate the full payload before committing any mutation to live state.
    const Status valid = DecodePayload(payload.value(), false);
    return valid.is_ok() ? DecodePayload(payload.value(), true) : valid;
}

} // namespace gbx::apps::mail_client
