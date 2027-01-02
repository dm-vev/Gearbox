/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   MailInboxModel.hpp
 *
 * Declares the zero-heap offline-first IMAP/SMTP companion mail model with
 * bounded message storage, draft editing, FIFO send queueing, and CRC-sealed
 * checkpoint persistence.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::mail_client
{

/// Logical mail folder assigned to each stored message.
enum class MailFolder : std::uint8_t
{
    Inbox = 0U,
    Sent = 1U,
    Drafts = 2U,
    Archive = 3U,
};

/// Bitmask flags attached to a MailMessage.
enum class MailFlag : std::uint8_t
{
    None = 0U,
    Read = static_cast<std::uint8_t>(1U << 0U),
    Starred = static_cast<std::uint8_t>(1U << 1U),
    Flagged = static_cast<std::uint8_t>(1U << 2U),
};

/// Compact message header and snippet stored in the inbox table.
struct MailMessage
{
    std::uint32_t id{0U};                           ///< Unique message ID (>= 1).
    MailFolder folder{MailFolder::Inbox};           ///< Containing folder.
    std::uint8_t flags{0U};                         ///< Bitmask of MailFlag values.
    std::uint64_t timestampMs{0ULL};                ///< Message timestamp (ms).
    gbx::foundation::StaticString<47U> sender{};    ///< Sender address.
    gbx::foundation::StaticString<47U> recipient{}; ///< Recipient address.
    gbx::foundation::StaticString<63U> subject{};   ///< Subject line.
    gbx::foundation::StaticString<127U> snippet{};  ///< Truncated UTF-8 body preview.

    /// Returns true if the Read flag is set.
    [[nodiscard]] bool IsRead() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(MailFlag::Read)) != 0U;
    }
    /// Returns true if the Starred flag is set.
    [[nodiscard]] bool IsStarred() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(MailFlag::Starred)) != 0U;
    }
    /// Returns true if the Flagged flag is set.
    [[nodiscard]] bool IsFlagged() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(MailFlag::Flagged)) != 0U;
    }
};

/// In-progress outbound email draft before queueing into the outbox.
struct MailDraft
{
    gbx::foundation::StaticString<47U> recipient{}; ///< Draft recipient address.
    gbx::foundation::StaticString<63U> subject{};   ///< Draft subject line.
    gbx::foundation::StaticString<159U> body{};     ///< Draft plain-text body.
    bool active{false};                             ///< True when a draft has been populated.
};

/// Outbound message queued locally until the companion bridge confirms send.
struct QueuedMail
{
    std::uint32_t queueId{0U};                      ///< Monotonic outbox entry ID (>= 1).
    std::uint64_t queuedAtMs{0ULL};                 ///< Enqueue timestamp (ms).
    gbx::foundation::StaticString<47U> recipient{}; ///< Target recipient address.
    gbx::foundation::StaticString<63U> subject{};   ///< Outbound subject line.
    gbx::foundation::StaticString<159U> body{};     ///< Outbound plain-text body.
};

/// Per-folder message tallies returned by MailInboxModel::GetFolderCounts.
struct MailFolderCounts
{
    std::size_t inbox{0U};       ///< Total messages in Inbox.
    std::size_t sent{0U};        ///< Total messages in Sent.
    std::size_t drafts{0U};      ///< Total messages in Drafts.
    std::size_t archive{0U};     ///< Total messages in Archive.
    std::size_t inboxUnread{0U}; ///< Unread messages in Inbox.
};

/// Offline-first IMAP/SMTP companion mail state model with zero dynamic allocation.
class MailInboxModel
{
public:
    static constexpr std::size_t kMaxMessages = 16U;
    static constexpr std::size_t kMaxQueued = 6U;
    static constexpr std::size_t kMaxPayloadBytes = 8192U;
    static constexpr std::uint32_t kCheckpointMagic = 0x474D4C31U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    /// Inserts a message, auto-assigning an ID when message.id == 0.
    [[nodiscard]] gbx::foundation::Status AddMessage(const MailMessage& message) noexcept;
    /// Moves an existing message to @p folder.
    [[nodiscard]] gbx::foundation::Status MoveToFolder(std::uint32_t messageId,
                                                       MailFolder folder) noexcept;
    /// Sets or clears the Read flag on @p messageId.
    [[nodiscard]] gbx::foundation::Status SetRead(std::uint32_t messageId, bool read) noexcept;
    /// Toggles the Starred flag on @p messageId.
    [[nodiscard]] gbx::foundation::Status ToggleStar(std::uint32_t messageId) noexcept
    {
        return ToggleBit(messageId, MailFlag::Starred);
    }
    /// Toggles the Flagged flag on @p messageId.
    [[nodiscard]] gbx::foundation::Status ToggleFlag(std::uint32_t messageId) noexcept
    {
        return ToggleBit(messageId, MailFlag::Flagged);
    }
    /// Finds a message by ID, or returns nullptr if not present.
    [[nodiscard]] const MailMessage* FindMessage(std::uint32_t messageId) const noexcept;

    /// Computes total and unread counts across all mail folders.
    [[nodiscard]] MailFolderCounts GetFolderCounts() const noexcept;
    /// Writes message IDs belonging to @p folder into @p outIds; returns count written.
    [[nodiscard]] std::size_t ListFolder(MailFolder folder,
                                         std::span<std::uint32_t> outIds) const noexcept;
    /// Case-insensitively matches @p query against message subject and sender.
    [[nodiscard]] std::size_t Search(std::string_view query,
                                     std::span<std::uint32_t> outIds) const noexcept;

    /// Populates and activates the outbound draft buffer.
    [[nodiscard]] gbx::foundation::Status
    SetDraft(std::string_view recipient, std::string_view subject, std::string_view body) noexcept;
    /// Resets the outbound draft buffer and marks it inactive.
    void ClearDraft() noexcept { m_draft = MailDraft{}; }
    /// Returns a read-only view of the active draft.
    [[nodiscard]] const MailDraft& GetDraft() const noexcept { return m_draft; }

    /// Validates and moves the active draft into the offline send queue.
    [[nodiscard]] gbx::foundation::Expected<std::uint32_t>
    QueueDraftForSend(std::uint64_t timestampMs) noexcept;
    /// Returns the oldest queued outbound message without removing it.
    [[nodiscard]] const QueuedMail* PeekNextQueued() const noexcept
    {
        return (m_outboxCount > 0U) ? &m_outbox[0U] : nullptr;
    }
    [[nodiscard]] const QueuedMail* QueuedAt(std::size_t i) const noexcept
    {
        return i < m_outboxCount ? &m_outbox[i] : nullptr;
    }
    bool RemoveQueued(std::uint32_t id) noexcept;
    [[nodiscard]] bool RecoverQueued(const QueuedMail& mail) noexcept
    {
        if (!mail.queueId || mail.queueId == UINT32_MAX || m_outboxCount == kMaxQueued ||
            HasQueued(mail.queueId))
            return false;
        m_outbox[m_outboxCount++] = mail;
        if (m_nextQueueId <= mail.queueId)
            m_nextQueueId = mail.queueId + 1;
        if (m_draft.active && m_draft.recipient.view() == mail.recipient.view() &&
            m_draft.subject.view() == mail.subject.view() &&
            m_draft.body.view() == mail.body.view())
            ClearDraft();
        return true;
    }
    [[nodiscard]] std::uint32_t NextQueueId() const noexcept { return m_nextQueueId; }
    bool DeleteMessage(std::uint32_t id) noexcept;
    void RestoreDraft(const MailDraft& draft) noexcept { m_draft = draft; }
    /// Records a queued message as Sent (with a UTF-8 safe snippet) and removes it from outbox.
    [[nodiscard]] gbx::foundation::Status MarkQueuedSent(std::uint32_t queueId,
                                                         std::uint64_t sentTimestampMs) noexcept;

    [[nodiscard]] std::uint32_t NextMessageId() const noexcept { return m_nextMessageId; }
    void UndoQueue(std::uint32_t id, const MailDraft& draft) noexcept
    {
        if (m_outboxCount && m_outbox[m_outboxCount - 1].queueId == id)
        {
            m_outbox[--m_outboxCount] = {};
            m_draft = draft;
        }
    }
    [[nodiscard]] bool HasQueued(std::uint32_t id) const noexcept
    {
        for (std::size_t i = 0; i < m_outboxCount; ++i)
            if (m_outbox[i].queueId == id)
                return true;
        return false;
    }
    [[nodiscard]] bool ReserveInboxSlot() noexcept
    {
        if (m_messageCount < kMaxMessages)
        {
            return true;
        }
        for (std::size_t i = 0; i < m_messageCount; ++i)
        {
            if (m_messages[i].folder == MailFolder::Drafts || m_messages[i].IsStarred())
            {
                continue;
            }
            for (; i + 1 < m_messageCount; ++i)
            {
                m_messages[i] = m_messages[i + 1];
            }
            --m_messageCount;
            return true;
        }
        return false;
    }

    /// Returns the total number of stored messages across all folders.
    [[nodiscard]] std::size_t MessageCount() const noexcept { return m_messageCount; }
    /// Returns the number of outbound messages awaiting transmission.
    [[nodiscard]] std::size_t OutboxCount() const noexcept { return m_outboxCount; }

    /// Serializes messages, draft state, and outbox queue into a CRC-sealed envelope.
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Validates and atomically restores inbox state from a sealed checkpoint envelope.
    [[nodiscard]] gbx::foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

private:
    [[nodiscard]] MailMessage* FindMutableMessage(std::uint32_t messageId) noexcept
    {
        return const_cast<MailMessage*>(
            const_cast<const MailInboxModel*>(this)->FindMessage(messageId));
    }
    [[nodiscard]] gbx::foundation::Status ToggleBit(std::uint32_t messageId,
                                                    MailFlag flag) noexcept;
    [[nodiscard]] gbx::foundation::Status DecodePayload(std::span<const std::uint8_t> payload,
                                                        bool apply) noexcept;

    std::array<MailMessage, kMaxMessages> m_messages{};
    std::size_t m_messageCount{0U};
    std::uint32_t m_nextMessageId{1U};
    MailDraft m_draft{};
    std::array<QueuedMail, kMaxQueued> m_outbox{};
    std::size_t m_outboxCount{0U};
    std::uint32_t m_nextQueueId{1U};
};

} // namespace gbx::apps::mail_client
