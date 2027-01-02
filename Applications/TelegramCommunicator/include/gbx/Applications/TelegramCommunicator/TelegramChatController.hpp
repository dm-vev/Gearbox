#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{
class BinaryWriter;
} // namespace gbx::foundation

namespace gbx::apps::telegram_communicator
{

/// Telegram conversation category.
enum class DialogKind : std::uint8_t
{
    DirectUser = 0U,
    Group = 1U,
    Channel = 2U,
    SavedMessages = 3U,
};

/// Delivery status tracked for outgoing messages.
enum class DeliveryReceipt : std::uint8_t
{
    QueuedOffline = 0U,
    Uploading = 1U,
    Delivered = 2U,
    Read = 3U,
    Failed = 4U,
};

/// Bounded metadata for an RGB565 thumbnail/media preview attachment.
struct MediaPreviewMeta
{
    static constexpr std::uint16_t kMaxWidth = 320U;
    static constexpr std::uint16_t kMaxHeight = 240U;

    std::uint64_t fileId{0ULL};
    std::uint16_t width{0U};
    std::uint16_t height{0U};
    std::uint32_t encodedBytes{0U};
    bool cachedOnSd{false};

    [[nodiscard]] constexpr bool IsValidRgb565() const noexcept
    {
        return width > 0U && height > 0U && width <= kMaxWidth && height <= kMaxHeight &&
               encodedBytes ==
                   static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height) * 2U;
    }
};

/// Folder grouping entry for filtering the dialog roster.
struct TelegramFolder
{
    std::uint16_t folderId{0U};
    bool muted{false};
    foundation::StaticString<31U> title{};
};

/// Dialog roster record with unread count, pin/mute flags, and last preview text.
struct TelegramDialog
{
    std::int64_t dialogId{0LL};
    std::uint16_t folderId{0U};
    DialogKind kind{DialogKind::DirectUser};
    std::uint16_t unreadCount{0U};
    bool pinned{false};
    bool muted{false};
    bool hasQueuedOutbox{false};
    foundation::StaticString<47U> title{};
    foundation::StaticString<63U> lastPreview{};
};

/// Per-dialog offline draft and optional reply anchor.
struct TelegramDraftSlot
{
    std::int64_t dialogId{0LL};
    std::int64_t replyToMessageId{0LL};
    foundation::StaticString<127U> text{};
};

/// Cached incoming or outgoing Telegram message entry.
struct TelegramMessage
{
    std::int64_t messageId{0LL};
    std::int64_t dialogId{0LL};
    std::int64_t replyToMessageId{0LL};
    bool outgoing{false};
    bool queuedOutbox{false};
    DeliveryReceipt receipt{DeliveryReceipt::QueuedOffline};
    bool hasMedia{false};
    MediaPreviewMeta media{};
    foundation::StaticString<31U> sender{};
    foundation::StaticString<159U> text{};
};

/// Hit produced by `TelegramChatController::SearchLocal()`.
struct SearchMatch
{
    std::int64_t dialogId{0LL};
    std::int64_t messageId{0LL};
    bool isDialogTitle{false};
};

/// Fixed-capacity offline Telegram state machine with checkpoint persistence.
class TelegramChatController
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x47544C47U; // "GTLG"
    static constexpr std::uint32_t kCheckpointVersion = 1U;
    static constexpr std::size_t kMaxFolders = 4U;
    static constexpr std::size_t kMaxDialogs = 6U;
    static constexpr std::size_t kMaxDrafts = 6U;
    static constexpr std::size_t kMaxMessages = 10U;
    static constexpr std::size_t kMaxCheckpointPayloadBytes = 4608U;

    constexpr TelegramChatController() noexcept = default;

    void Reset() noexcept
    {
        m_folderCount = m_dialogCount = m_draftCount = m_messageCount = 0U;
        m_activeFolderId = 0U;
        m_activeDialogId = 0LL;
        m_nextMessageId = 1LL;
    }

    [[nodiscard]] foundation::Status AddFolder(std::uint16_t id, std::string_view title,
                                               bool muted = false) noexcept;
    [[nodiscard]] foundation::Status SelectFolder(std::uint16_t fid) noexcept
    {
        for (std::size_t i = 0U; fid != 0U && i < m_folderCount; ++i)
        {
            if (m_folders[i].folderId == fid)
            {
                return (m_activeFolderId = fid, foundation::Status::ok());
            }
        }
        return (fid == 0U) ? (m_activeFolderId = 0U, foundation::Status::ok())
                           : foundation::Status{foundation::StatusCode::NotFound};
    }
    [[nodiscard]] std::uint16_t ActiveFolderId() const noexcept { return m_activeFolderId; }
    [[nodiscard]] std::size_t FolderCount() const noexcept { return m_folderCount; }
    [[nodiscard]] const TelegramFolder* FolderAt(std::size_t i) const noexcept
    {
        return (i < m_folderCount) ? &m_folders[i] : nullptr;
    }

    [[nodiscard]] foundation::Status AddDialog(std::int64_t id, std::uint16_t fid, DialogKind kind,
                                               std::string_view title, bool pinned = false,
                                               bool muted = false) noexcept;
    [[nodiscard]] foundation::Status SelectDialog(std::int64_t id) noexcept
    {
        TelegramDialog* d = FindMutableDialog(id);
        return (d == nullptr)
                   ? foundation::Status{foundation::StatusCode::NotFound}
                   : (m_activeDialogId = id, d->unreadCount = 0U, foundation::Status::ok());
    }
    void CloseDialog() noexcept { m_activeDialogId = 0; }
    bool DeleteDialog(std::int64_t id) noexcept;
    [[nodiscard]] foundation::Status SetDialogPinned(std::int64_t id, bool pinned) noexcept
    {
        TelegramDialog* d = FindMutableDialog(id);
        return (d != nullptr) ? (d->pinned = pinned, foundation::Status::ok())
                              : foundation::Status{foundation::StatusCode::NotFound};
    }
    [[nodiscard]] foundation::Status SetDialogMuted(std::int64_t id, bool muted) noexcept
    {
        TelegramDialog* d = FindMutableDialog(id);
        return (d != nullptr) ? (d->muted = muted, foundation::Status::ok())
                              : foundation::Status{foundation::StatusCode::NotFound};
    }
    [[nodiscard]] std::int64_t ActiveDialogId() const noexcept { return m_activeDialogId; }
    [[nodiscard]] std::size_t DialogCount() const noexcept { return m_dialogCount; }
    [[nodiscard]] const TelegramDialog* DialogAt(std::size_t i) const noexcept
    {
        return (i < m_dialogCount) ? &m_dialogs[i] : nullptr;
    }
    [[nodiscard]] const TelegramDialog* FindDialog(std::int64_t id) const noexcept
    {
        for (std::size_t i = 0U; i < m_dialogCount; ++i)
        {
            if (m_dialogs[i].dialogId == id)
            {
                return &m_dialogs[i];
            }
        }
        return nullptr;
    }
    [[nodiscard]] std::size_t CountVisibleDialogs() const noexcept
    {
        std::size_t n = 0U;
        for (std::size_t i = 0U; i < m_dialogCount; ++i)
        {
            n += (m_activeFolderId == 0U || m_dialogs[i].folderId == m_activeFolderId) ? 1U : 0U;
        }
        return n;
    }
    [[nodiscard]] std::uint32_t TotalUnmutedUnread() const noexcept
    {
        std::uint32_t n = 0U;
        for (std::size_t i = 0U; i < m_dialogCount; ++i)
        {
            n += (!m_dialogs[i].muted) ? m_dialogs[i].unreadCount : 0U;
        }
        return n;
    }

    [[nodiscard]] foundation::Status SaveDraft(std::int64_t did, std::string_view draftUtf8,
                                               std::int64_t replyTo = 0LL) noexcept;
    [[nodiscard]] foundation::Status ClearDraft(std::int64_t did) noexcept;
    [[nodiscard]] const TelegramDraftSlot* FindDraft(std::int64_t id) const noexcept
    {
        for (std::size_t i = 0U; i < m_draftCount; ++i)
        {
            if (m_drafts[i].dialogId == id)
            {
                return &m_drafts[i];
            }
        }
        return nullptr;
    }

    [[nodiscard]] foundation::Expected<std::int64_t>
    IngestIncoming(std::int64_t d, std::string_view s, std::string_view t, std::int64_t r = 0LL,
                   const MediaPreviewMeta* m = nullptr) noexcept
    {
        return AppendMessage(d, s, t, r, false, m);
    }
    [[nodiscard]] foundation::Expected<std::int64_t>
    QueueOutgoing(std::int64_t d, std::string_view t, std::int64_t r = 0LL,
                  const MediaPreviewMeta* m = nullptr) noexcept
    {
        return AppendMessage(d, {}, t, r, true, m);
    }
    [[nodiscard]] bool RecoverOutgoing(std::int64_t id, std::int64_t dialog,
                                       std::string_view text) noexcept
    {
        if (id <= 0 || id == INT64_MAX || FindMessage(id) || !FindDialog(dialog) || text.empty() ||
            text.size() > TelegramMessage{}.text.capacity() || !ReserveMessage())
            return false;
        const auto next = m_nextMessageId;
        m_nextMessageId = id;
        const auto restored = QueueOutgoing(dialog, text);
        if (!restored || m_nextMessageId < next)
            m_nextMessageId = next;
        if (const auto* draft = FindDraft(dialog); restored && draft && draft->text.view() == text)
            (void)ClearDraft(dialog);
        return restored.has_value();
    }
    [[nodiscard]] foundation::Status UpdateReceipt(std::int64_t id,
                                                   DeliveryReceipt receipt) noexcept;
    [[nodiscard]] bool ReserveMessage() noexcept
    {
        if (m_messageCount < kMaxMessages)
        {
            return true;
        }
        std::size_t i = 0;
        while (i < m_messageCount && m_messages[i].queuedOutbox)
        {
            ++i;
        }
        if (i == m_messageCount)
        {
            return false;
        }
        for (; i + 1 < m_messageCount; ++i)
        {
            m_messages[i] = m_messages[i + 1];
        }
        --m_messageCount;
        return true;
    }
    [[nodiscard]] std::size_t MessageCount() const noexcept { return m_messageCount; }
    [[nodiscard]] const TelegramMessage* MessageAt(std::size_t i) const noexcept
    {
        return (i < m_messageCount) ? &m_messages[i] : nullptr;
    }
    [[nodiscard]] const TelegramMessage* FindMessage(std::int64_t id) const noexcept
    {
        for (std::size_t i = 0U; i < m_messageCount; ++i)
        {
            if (m_messages[i].messageId == id)
            {
                return &m_messages[i];
            }
        }
        return nullptr;
    }
    [[nodiscard]] std::size_t OutboxCount() const noexcept
    {
        std::size_t n = 0U;
        for (std::size_t i = 0U; i < m_messageCount; ++i)
        {
            n += m_messages[i].queuedOutbox ? 1U : 0U;
        }
        return n;
    }
    [[nodiscard]] std::size_t SearchLocal(std::string_view queryUtf8,
                                          std::span<SearchMatch> outMatches) const noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    [[nodiscard]] foundation::Status
    LoadCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

private:
    [[nodiscard]] TelegramDialog* FindMutableDialog(std::int64_t id) noexcept
    {
        return const_cast<TelegramDialog*>(FindDialog(id));
    }
    [[nodiscard]] TelegramDraftSlot* FindMutableDraft(std::int64_t id) noexcept
    {
        return const_cast<TelegramDraftSlot*>(FindDraft(id));
    }
    [[nodiscard]] TelegramMessage* FindMutableMessage(std::int64_t id) noexcept
    {
        return const_cast<TelegramMessage*>(FindMessage(id));
    }
    [[nodiscard]] foundation::Expected<std::int64_t>
    AppendMessage(std::int64_t did, std::string_view sender, std::string_view text,
                  std::int64_t replyTo, bool outgoing, const MediaPreviewMeta* media) noexcept;
    void RefreshOutboxFlags() noexcept;
    [[nodiscard]] foundation::Status WritePayload(foundation::BinaryWriter& w) const noexcept;
    [[nodiscard]] foundation::Status DecodePayload(std::span<const std::uint8_t> payload,
                                                   bool apply) noexcept;

    std::array<TelegramFolder, kMaxFolders> m_folders{};
    std::array<TelegramDialog, kMaxDialogs> m_dialogs{};
    std::array<TelegramDraftSlot, kMaxDrafts> m_drafts{};
    std::array<TelegramMessage, kMaxMessages> m_messages{};
    std::size_t m_folderCount{0U};
    std::size_t m_dialogCount{0U};
    std::size_t m_draftCount{0U};
    std::size_t m_messageCount{0U};
    std::uint16_t m_activeFolderId{0U};
    std::int64_t m_activeDialogId{0LL};
    std::int64_t m_nextMessageId{1LL};
};

} // namespace gbx::apps::telegram_communicator
