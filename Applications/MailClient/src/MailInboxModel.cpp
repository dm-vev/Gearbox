#include "gbx/Applications/MailClient/MailInboxModel.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::apps::mail_client
{
namespace
{
using namespace gbx::foundation;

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

Status MailInboxModel::AddMessage(const MailMessage& message) noexcept
{
    const std::uint32_t id = (message.id == 0U) ? m_nextMessageId : message.id;
    if (m_messageCount >= kMaxMessages)
        return StatusCode::QueueFull;
    if (FindMessage(id) != nullptr)
        return StatusCode::AlreadyExists;
    if (!IsValidFolder(static_cast<std::uint8_t>(message.folder)))
        return StatusCode::InvalidArgument;
    MailMessage copy = message;
    copy.id = id;
    copy.flags = static_cast<std::uint8_t>(copy.flags & kValidFlags);
    m_messages[m_messageCount++] = copy;
    m_nextMessageId = (id >= m_nextMessageId) ? (id + 1U) : m_nextMessageId;
    return Status::ok();
}

Status MailInboxModel::MoveToFolder(std::uint32_t messageId, MailFolder folder) noexcept
{
    if (!IsValidFolder(static_cast<std::uint8_t>(folder)))
        return StatusCode::InvalidArgument;
    MailMessage* msg = FindMutableMessage(messageId);
    if (msg == nullptr)
        return StatusCode::NotFound;
    msg->folder = folder;
    return Status::ok();
}

Status MailInboxModel::SetRead(std::uint32_t messageId, bool read) noexcept
{
    MailMessage* msg = FindMutableMessage(messageId);
    if (msg == nullptr)
        return StatusCode::NotFound;
    const auto bit = static_cast<std::uint8_t>(MailFlag::Read);
    msg->flags = read ? static_cast<std::uint8_t>(msg->flags | bit)
                      : static_cast<std::uint8_t>(msg->flags & static_cast<std::uint8_t>(~bit));
    return Status::ok();
}

Status MailInboxModel::ToggleBit(std::uint32_t messageId, MailFlag flag) noexcept
{
    MailMessage* msg = FindMutableMessage(messageId);
    if (msg == nullptr)
        return StatusCode::NotFound;
    msg->flags = static_cast<std::uint8_t>(msg->flags ^ static_cast<std::uint8_t>(flag));
    return Status::ok();
}

const MailMessage* MailInboxModel::FindMessage(std::uint32_t messageId) const noexcept
{
    for (std::size_t i = 0U; i < m_messageCount; ++i)
        if (m_messages[i].id == messageId)
            return &m_messages[i];
    return nullptr;
}

MailFolderCounts MailInboxModel::GetFolderCounts() const noexcept
{
    MailFolderCounts c{};
    for (std::size_t i = 0U; i < m_messageCount; ++i)
    {
        const MailMessage& m = m_messages[i];
        c.inbox += (m.folder == MailFolder::Inbox) ? 1U : 0U;
        c.inboxUnread += (m.folder == MailFolder::Inbox && !m.IsRead()) ? 1U : 0U;
        c.sent += (m.folder == MailFolder::Sent) ? 1U : 0U;
        c.drafts += (m.folder == MailFolder::Drafts) ? 1U : 0U;
        c.archive += (m.folder == MailFolder::Archive) ? 1U : 0U;
    }
    return c;
}

std::size_t MailInboxModel::ListFolder(MailFolder folder,
                                       std::span<std::uint32_t> outIds) const noexcept
{
    std::size_t n = 0U;
    for (std::size_t i = 0U; i < m_messageCount && n < outIds.size(); ++i)
        if (m_messages[i].folder == folder)
            outIds[n++] = m_messages[i].id;
    return n;
}

std::size_t MailInboxModel::Search(std::string_view query,
                                   std::span<std::uint32_t> outIds) const noexcept
{
    const std::string_view q = AsciiText::TrimWhitespace(query);
    std::size_t n = 0U;
    for (std::size_t i = 0U; i < m_messageCount && n < outIds.size(); ++i)
    {
        const MailMessage& m = m_messages[i];
        if (q.empty() || AsciiText::ContainsIgnoreCase(m.subject.view(), q) ||
            AsciiText::ContainsIgnoreCase(m.sender.view(), q))
            outIds[n++] = m.id;
    }
    return n;
}

Status MailInboxModel::SetDraft(std::string_view recipient, std::string_view subject,
                                std::string_view body) noexcept
{
    const bool ok = recipient.size() <= 47U && subject.size() <= 63U && body.size() <= 159U &&
                    m_draft.recipient.assign(recipient) && m_draft.subject.assign(subject) &&
                    m_draft.body.assign(body);
    m_draft.active = ok ? true : m_draft.active;
    return ok ? Status::ok() : StatusCode::BufferTooSmall;
}

Expected<std::uint32_t> MailInboxModel::QueueDraftForSend(std::uint64_t timestampMs) noexcept
{
    const bool ready = m_draft.active &&
                       !AsciiText::TrimWhitespace(m_draft.recipient.view()).empty() &&
                       !AsciiText::TrimWhitespace(m_draft.subject.view()).empty();
    if (!ready)
        return unexpected(Status{StatusCode::InvalidState});
    if (m_outboxCount >= kMaxQueued)
        return unexpected(Status{StatusCode::QueueFull});
    QueuedMail item{m_nextQueueId++, timestampMs, {}, {}, {}};
    const bool copied = item.recipient.assign(m_draft.recipient.view()) &&
                        item.subject.assign(m_draft.subject.view()) &&
                        item.body.assign(m_draft.body.view());
    if (!copied)
        return unexpected(Status{StatusCode::InternalError});
    m_outbox[m_outboxCount++] = item;
    ClearDraft();
    return item.queueId;
}

Status MailInboxModel::MarkQueuedSent(std::uint32_t queueId, std::uint64_t sentTimestampMs) noexcept
{
    std::size_t idx = 0U;
    while (idx < m_outboxCount && m_outbox[idx].queueId != queueId)
        ++idx;
    if (idx == m_outboxCount)
        return StatusCode::NotFound;
    MailMessage sent{0U,
                     MailFolder::Sent,
                     static_cast<std::uint8_t>(MailFlag::Read),
                     sentTimestampMs,
                     {},
                     {},
                     {},
                     {}};
    const auto& q = m_outbox[idx];
    const std::size_t snipLen = gbx::foundation::utf8::safe_prefix_length(q.body.view(), 127U);
    const bool ok = sent.sender.assign("me@local") && sent.recipient.assign(q.recipient.view()) &&
                    sent.subject.assign(q.subject.view()) &&
                    sent.snippet.assign(q.body.view().substr(0U, snipLen));
    if (!ok)
        return StatusCode::InternalError;
    if (const Status st = AddMessage(sent); !st.is_ok())
        return st;
    for (std::size_t i = idx + 1U; i < m_outboxCount; ++i)
        m_outbox[i - 1U] = m_outbox[i];
    --m_outboxCount;
    m_outbox[m_outboxCount] = QueuedMail{};
    return Status::ok();
}

Expected<std::size_t>
MailInboxModel::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter w{payload};
    bool ok = w.WriteU32(m_nextMessageId).is_ok() && w.WriteU32(m_nextQueueId).is_ok() &&
              w.WriteU16(static_cast<std::uint16_t>(m_messageCount)).is_ok();
    for (std::size_t i = 0U; i < m_messageCount && ok; ++i)
        ok = WriteMsg(w, m_messages[i]);
    ok = ok && w.WriteU8(m_draft.active ? 1U : 0U).is_ok() &&
         w.WriteLengthPrefixedString(m_draft.recipient.view()).is_ok() &&
         w.WriteLengthPrefixedString(m_draft.subject.view()).is_ok() &&
         w.WriteLengthPrefixedString(m_draft.body.view()).is_ok() &&
         w.WriteU16(static_cast<std::uint16_t>(m_outboxCount)).is_ok();
    for (std::size_t i = 0U; i < m_outboxCount && ok; ++i)
        ok = WriteQueued(w, m_outbox[i]);
    if (!ok)
        return unexpected(w.GetStatus().is_ok() ? Status{StatusCode::BufferTooSmall}
                                                : w.GetStatus());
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
        return StatusCode::MalformedPayload;
    if (apply)
    {
        m_nextMessageId = nextMsg.value();
        m_nextQueueId = nextQ.value();
        m_messageCount = msgCount.value();
    }
    MailMessage sMsg{};
    for (std::size_t i = 0U; i < msgCount.value(); ++i)
        if (!ReadMsg(r, apply ? m_messages[i] : sMsg, apply))
            return StatusCode::MalformedPayload;
    const auto active = r.ReadU8();
    MailDraft sDraft{};
    MailDraft& d = apply ? m_draft : sDraft;
    if (!active.has_value() || active.value() > 1U || !ReadStr(r, d.recipient, apply) ||
        !ReadStr(r, d.subject, apply) || !ReadStr(r, d.body, apply))
        return StatusCode::MalformedPayload;
    d.active = apply ? (active.value() == 1U) : d.active;
    const auto qCount = r.ReadU16();
    if (!qCount.has_value() || qCount.value() > kMaxQueued)
        return StatusCode::MalformedPayload;
    m_outboxCount = apply ? qCount.value() : m_outboxCount;
    QueuedMail sQ{};
    for (std::size_t i = 0U; i < qCount.value(); ++i)
        if (!ReadQueued(r, apply ? m_outbox[i] : sQ, apply))
            return StatusCode::MalformedPayload;
    return r.IsAtEnd() ? Status::ok() : StatusCode::MalformedPayload;
}

Status MailInboxModel::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    if (!payload.has_value())
        return payload.error();
    const Status valid = DecodePayload(payload.value(), false);
    return valid.is_ok() ? DecodePayload(payload.value(), true) : valid;
}

} // namespace gbx::apps::mail_client
