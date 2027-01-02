/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   MailInboxModel.cpp
 *
 * Implements MailInboxModel message storage, flag/folder mutations, substring
 * search, draft validation, and offline outbox queueing with UTF-8 safe
 * snippet truncation.
 */

#include "gbx/Applications/MailClient/MailInboxModel.hpp"

#include "gbx/Foundation/AsciiText.hpp"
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
} // namespace

Status MailInboxModel::AddMessage(const MailMessage& message) noexcept
{
    const std::uint32_t id = (message.id == 0U) ? m_nextMessageId : message.id;
    if (m_messageCount >= kMaxMessages)
    {
        return StatusCode::QueueFull;
    }
    if (FindMessage(id) != nullptr)
    {
        return StatusCode::AlreadyExists;
    }
    if (!IsValidFolder(static_cast<std::uint8_t>(message.folder)))
    {
        return StatusCode::InvalidArgument;
    }
    MailMessage copy = message;
    copy.id = id;
    // Mask out any reserved flag bits so stored messages only carry defined MailFlag values.
    copy.flags = static_cast<std::uint8_t>(copy.flags & kValidFlags);
    m_messages[m_messageCount++] = copy;
    m_nextMessageId = (id >= m_nextMessageId) ? (id + 1U) : m_nextMessageId;
    return Status::ok();
}

Status MailInboxModel::MoveToFolder(std::uint32_t messageId, MailFolder folder) noexcept
{
    if (!IsValidFolder(static_cast<std::uint8_t>(folder)))
    {
        return StatusCode::InvalidArgument;
    }
    MailMessage* msg = FindMutableMessage(messageId);
    if (msg == nullptr)
    {
        return StatusCode::NotFound;
    }
    msg->folder = folder;
    return Status::ok();
}

Status MailInboxModel::SetRead(std::uint32_t messageId, bool read) noexcept
{
    MailMessage* msg = FindMutableMessage(messageId);
    if (msg == nullptr)
    {
        return StatusCode::NotFound;
    }
    const auto bit = static_cast<std::uint8_t>(MailFlag::Read);
    msg->flags = read ? static_cast<std::uint8_t>(msg->flags | bit)
                      : static_cast<std::uint8_t>(msg->flags & static_cast<std::uint8_t>(~bit));
    return Status::ok();
}

Status MailInboxModel::ToggleBit(std::uint32_t messageId, MailFlag flag) noexcept
{
    MailMessage* msg = FindMutableMessage(messageId);
    if (msg == nullptr)
    {
        return StatusCode::NotFound;
    }
    msg->flags = static_cast<std::uint8_t>(msg->flags ^ static_cast<std::uint8_t>(flag));
    return Status::ok();
}

const MailMessage* MailInboxModel::FindMessage(std::uint32_t messageId) const noexcept
{
    for (std::size_t i = 0U; i < m_messageCount; ++i)
    {
        if (m_messages[i].id == messageId)
        {
            return &m_messages[i];
        }
    }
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
    {
        if (m_messages[i].folder == folder)
        {
            outIds[n++] = m_messages[i].id;
        }
    }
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
        {
            outIds[n++] = m.id;
        }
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
    {
        return unexpected(Status{StatusCode::InvalidState});
    }
    if (m_outboxCount >= kMaxQueued)
    {
        return unexpected(Status{StatusCode::QueueFull});
    }
    QueuedMail item{m_nextQueueId++, timestampMs, {}, {}, {}};
    const bool copied = item.recipient.assign(m_draft.recipient.view()) &&
                        item.subject.assign(m_draft.subject.view()) &&
                        item.body.assign(m_draft.body.view());
    if (!copied)
    {
        return unexpected(Status{StatusCode::InternalError});
    }
    m_outbox[m_outboxCount++] = item;
    ClearDraft();
    return item.queueId;
}

bool MailInboxModel::DeleteMessage(std::uint32_t id) noexcept
{
    for (std::size_t i = 0; i < m_messageCount; ++i)
    {
        if (m_messages[i].id != id)
            continue;
        for (; i + 1 < m_messageCount; ++i)
            m_messages[i] = m_messages[i + 1];
        m_messages[--m_messageCount] = {};
        return true;
    }
    return false;
}

bool MailInboxModel::RemoveQueued(std::uint32_t id) noexcept
{
    for (std::size_t i = 0; i < m_outboxCount; ++i)
    {
        if (m_outbox[i].queueId != id)
            continue;
        for (; i + 1 < m_outboxCount; ++i)
            m_outbox[i] = m_outbox[i + 1];
        m_outbox[--m_outboxCount] = {};
        return true;
    }
    return false;
}

Status MailInboxModel::MarkQueuedSent(std::uint32_t queueId, std::uint64_t sentTimestampMs) noexcept
{
    std::size_t idx = 0U;
    while (idx < m_outboxCount && m_outbox[idx].queueId != queueId)
    {
        ++idx;
    }
    if (idx == m_outboxCount)
    {
        return StatusCode::NotFound;
    }
    MailMessage sent{0U,
                     MailFolder::Sent,
                     static_cast<std::uint8_t>(MailFlag::Read),
                     sentTimestampMs,
                     {},
                     {},
                     {},
                     {}};
    const auto& q = m_outbox[idx];
    // Truncate on a UTF-8 codepoint boundary so the Sent folder snippet stays valid UTF-8.
    const std::size_t snipLen = gbx::foundation::utf8::safe_prefix_length(q.body.view(), 127U);
    const bool ok = sent.sender.assign("Me") && sent.recipient.assign(q.recipient.view()) &&
                    sent.subject.assign(q.subject.view()) &&
                    sent.snippet.assign(q.body.view().substr(0U, snipLen));
    if (!ok)
    {
        return StatusCode::InternalError;
    }
    if (const Status st = AddMessage(sent); !st.is_ok())
    {
        return st;
    }
    (void)RemoveQueued(queueId);
    return Status::ok();
}

} // namespace gbx::apps::mail_client
