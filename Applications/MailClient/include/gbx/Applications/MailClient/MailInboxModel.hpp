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

enum class MailFolder : std::uint8_t
{
    Inbox = 0U,
    Sent = 1U,
    Drafts = 2U,
    Archive = 3U,
};

enum class MailFlag : std::uint8_t
{
    None = 0U,
    Read = static_cast<std::uint8_t>(1U << 0U),
    Starred = static_cast<std::uint8_t>(1U << 1U),
    Flagged = static_cast<std::uint8_t>(1U << 2U),
};

struct MailMessage
{
    std::uint32_t id{0U};
    MailFolder folder{MailFolder::Inbox};
    std::uint8_t flags{0U};
    std::uint64_t timestampMs{0ULL};
    gbx::foundation::StaticString<47U> sender{};
    gbx::foundation::StaticString<47U> recipient{};
    gbx::foundation::StaticString<63U> subject{};
    gbx::foundation::StaticString<127U> snippet{};

    [[nodiscard]] bool IsRead() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(MailFlag::Read)) != 0U;
    }
    [[nodiscard]] bool IsStarred() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(MailFlag::Starred)) != 0U;
    }
    [[nodiscard]] bool IsFlagged() const noexcept
    {
        return (flags & static_cast<std::uint8_t>(MailFlag::Flagged)) != 0U;
    }
};

struct MailDraft
{
    gbx::foundation::StaticString<47U> recipient{};
    gbx::foundation::StaticString<63U> subject{};
    gbx::foundation::StaticString<159U> body{};
    bool active{false};
};

struct QueuedMail
{
    std::uint32_t queueId{0U};
    std::uint64_t queuedAtMs{0ULL};
    gbx::foundation::StaticString<47U> recipient{};
    gbx::foundation::StaticString<63U> subject{};
    gbx::foundation::StaticString<159U> body{};
};

struct MailFolderCounts
{
    std::size_t inbox{0U};
    std::size_t sent{0U};
    std::size_t drafts{0U};
    std::size_t archive{0U};
    std::size_t inboxUnread{0U};
};

// Offline-first IMAP/SMTP companion mail state model with zero dynamic allocation.
class MailInboxModel
{
public:
    static constexpr std::size_t kMaxMessages = 16U;
    static constexpr std::size_t kMaxQueued = 6U;
    static constexpr std::size_t kMaxPayloadBytes = 8192U;
    static constexpr std::uint32_t kCheckpointMagic = 0x474D4C31U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    [[nodiscard]] gbx::foundation::Status AddMessage(const MailMessage& message) noexcept;
    [[nodiscard]] gbx::foundation::Status MoveToFolder(std::uint32_t messageId,
                                                       MailFolder folder) noexcept;
    [[nodiscard]] gbx::foundation::Status SetRead(std::uint32_t messageId, bool read) noexcept;
    [[nodiscard]] gbx::foundation::Status ToggleStar(std::uint32_t messageId) noexcept
    {
        return ToggleBit(messageId, MailFlag::Starred);
    }
    [[nodiscard]] gbx::foundation::Status ToggleFlag(std::uint32_t messageId) noexcept
    {
        return ToggleBit(messageId, MailFlag::Flagged);
    }
    [[nodiscard]] const MailMessage* FindMessage(std::uint32_t messageId) const noexcept;

    [[nodiscard]] MailFolderCounts GetFolderCounts() const noexcept;
    [[nodiscard]] std::size_t ListFolder(MailFolder folder,
                                         std::span<std::uint32_t> outIds) const noexcept;
    [[nodiscard]] std::size_t Search(std::string_view query,
                                     std::span<std::uint32_t> outIds) const noexcept;

    [[nodiscard]] gbx::foundation::Status
    SetDraft(std::string_view recipient, std::string_view subject, std::string_view body) noexcept;
    void ClearDraft() noexcept { m_draft = MailDraft{}; }
    [[nodiscard]] const MailDraft& GetDraft() const noexcept { return m_draft; }

    [[nodiscard]] gbx::foundation::Expected<std::uint32_t>
    QueueDraftForSend(std::uint64_t timestampMs) noexcept;
    [[nodiscard]] const QueuedMail* PeekNextQueued() const noexcept
    {
        return (m_outboxCount > 0U) ? &m_outbox[0U] : nullptr;
    }
    [[nodiscard]] gbx::foundation::Status MarkQueuedSent(std::uint32_t queueId,
                                                         std::uint64_t sentTimestampMs) noexcept;

    [[nodiscard]] std::size_t MessageCount() const noexcept { return m_messageCount; }
    [[nodiscard]] std::size_t OutboxCount() const noexcept { return m_outboxCount; }

    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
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
