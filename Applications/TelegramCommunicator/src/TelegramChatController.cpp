/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   TelegramChatController.cpp
 *
 * Implementation of offline Telegram folder/dialog/draft/message mutation,
 * delivery receipt transitions, outbox flagging, and case-insensitive search.
 */

#include "gbx/Applications/TelegramCommunicator/TelegramChatController.hpp"
#include "gbx/Foundation/Utf8.hpp"

#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::apps::telegram_communicator
{
using foundation::AsciiText;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;

Status TelegramChatController::AddFolder(std::uint16_t id, std::string_view title,
                                         bool muted) noexcept
{
    const std::string_view trimmed = AsciiText::TrimWhitespace(title);
    if (id == 0U || trimmed.empty())
    {
        return StatusCode::InvalidArgument;
    }
    for (std::size_t i = 0U; i < m_folderCount; ++i)
    {
        if (m_folders[i].folderId == id)
        {
            return StatusCode::AlreadyExists;
        }
    }
    if (m_folderCount >= kMaxFolders)
    {
        return StatusCode::QueueFull;
    }
    TelegramFolder& slot = m_folders[m_folderCount];
    if (!slot.title.assign(trimmed))
    {
        return StatusCode::BufferTooSmall;
    }
    slot.folderId = id;
    slot.muted = muted;
    ++m_folderCount;
    return Status::ok();
}

Status TelegramChatController::AddDialog(std::int64_t id, std::uint16_t fid, DialogKind kind,
                                         std::string_view title, bool pinned, bool muted) noexcept
{
    const std::string_view trimmed = AsciiText::TrimWhitespace(title);
    if (id == 0LL || trimmed.empty())
    {
        return StatusCode::InvalidArgument;
    }
    if (FindDialog(id) != nullptr)
    {
        return StatusCode::AlreadyExists;
    }
    if (fid != 0U)
    {
        bool found = false;
        for (std::size_t i = 0U; i < m_folderCount; ++i)
        {
            found = found || (m_folders[i].folderId == fid);
        }
        if (!found)
        {
            return StatusCode::NotFound;
        }
    }
    if (m_dialogCount >= kMaxDialogs)
    {
        return StatusCode::QueueFull;
    }
    TelegramDialog& d = m_dialogs[m_dialogCount];
    d = TelegramDialog{};
    if (!d.title.assign(trimmed))
    {
        return StatusCode::BufferTooSmall;
    }
    d.dialogId = id;
    d.folderId = fid;
    d.kind = kind;
    d.pinned = pinned;
    d.muted = muted;
    ++m_dialogCount;
    if (m_activeDialogId == 0LL)
    {
        m_activeDialogId = id;
    }
    return Status::ok();
}

Status TelegramChatController::SaveDraft(std::int64_t did, std::string_view draftUtf8,
                                         std::int64_t replyTo) noexcept
{
    if (FindDialog(did) == nullptr)
    {
        return StatusCode::NotFound;
    }
    if (draftUtf8.empty())
    {
        return ClearDraft(did);
    }
    if (draftUtf8.size() > 127U)
    {
        return StatusCode::MessageTooLarge;
    }
    TelegramDraftSlot* slot = FindMutableDraft(did);
    if (slot == nullptr)
    {
        if (m_draftCount >= kMaxDrafts)
        {
            return StatusCode::QueueFull;
        }
        slot = &m_drafts[m_draftCount++];
    }
    if (!slot->text.assign(draftUtf8))
    {
        return StatusCode::BufferTooSmall;
    }
    slot->dialogId = did;
    slot->replyToMessageId = replyTo;
    return Status::ok();
}

bool TelegramChatController::DeleteDialog(std::int64_t id) noexcept
{
    const auto* d = FindDialog(id);
    if (!d || d->hasQueuedOutbox)
        return false;
    (void)ClearDraft(id);
    if (m_activeDialogId == id)
        CloseDialog();
    std::size_t count = 0;
    for (std::size_t i = 0; i < m_messageCount; ++i)
        if (m_messages[i].dialogId != id)
            m_messages[count++] = m_messages[i];
    while (m_messageCount > count)
        m_messages[--m_messageCount] = {};
    for (auto i = static_cast<std::size_t>(d - m_dialogs.data()); i + 1 < m_dialogCount; ++i)
        m_dialogs[i] = m_dialogs[i + 1];
    m_dialogs[--m_dialogCount] = {};
    return true;
}

Status TelegramChatController::ClearDraft(std::int64_t did) noexcept
{
    for (std::size_t i = 0U; i < m_draftCount; ++i)
    {
        if (m_drafts[i].dialogId == did)
        {
            for (std::size_t j = i + 1U; j < m_draftCount; ++j)
            {
                m_drafts[j - 1U] = m_drafts[j];
            }
            --m_draftCount;
            m_drafts[m_draftCount] = TelegramDraftSlot{};
            return Status::ok();
        }
    }
    return Status::ok();
}

Expected<std::int64_t> TelegramChatController::AppendMessage(std::int64_t did,
                                                             std::string_view sender,
                                                             std::string_view text,
                                                             std::int64_t replyTo, bool outgoing,
                                                             const MediaPreviewMeta* media) noexcept
{
    TelegramDialog* dialog = FindMutableDialog(did);
    if (dialog == nullptr)
    {
        return unexpected(Status{StatusCode::NotFound});
    }
    if (text.empty() && media == nullptr)
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    if (media != nullptr && !media->IsValidRgb565())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    if (m_messageCount >= kMaxMessages)
    {
        return unexpected(Status{StatusCode::QueueFull});
    }
    TelegramMessage msg{};
    msg.messageId = m_nextMessageId;
    msg.dialogId = did;
    msg.replyToMessageId = replyTo;
    msg.outgoing = outgoing;
    msg.queuedOutbox = outgoing;
    msg.receipt = outgoing ? DeliveryReceipt::QueuedOffline : DeliveryReceipt::Read;
    if (!sender.empty() && !msg.sender.assign(sender))
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    if (!text.empty() && !msg.text.assign(text))
    {
        return unexpected(Status{StatusCode::MessageTooLarge});
    }
    if (media != nullptr)
    {
        msg.hasMedia = true;
        msg.media = *media;
    }
    m_messages[m_messageCount++] = msg;
    ++m_nextMessageId;
    const std::string_view preview = text.empty() ? std::string_view{"[media]"} : text;
    static_cast<void>(dialog->lastPreview.assign(
        preview.substr(0, foundation::utf8::safe_prefix_length(preview, 63))));
    // Only count incoming messages toward unread badges when their dialog is not active.
    if (!outgoing && did != m_activeDialogId && dialog->unreadCount < 0xFFFFU)
    {
        dialog->unreadCount = static_cast<std::uint16_t>(dialog->unreadCount + 1U);
    }
    RefreshOutboxFlags();
    return msg.messageId;
}

Status TelegramChatController::UpdateReceipt(std::int64_t id, DeliveryReceipt receipt) noexcept
{
    if (static_cast<std::uint8_t>(receipt) > static_cast<std::uint8_t>(DeliveryReceipt::Failed))
    {
        return StatusCode::InvalidArgument;
    }
    TelegramMessage* m = FindMutableMessage(id);
    if (m == nullptr)
    {
        return StatusCode::NotFound;
    }
    // Incoming messages cannot revert to outgoing-only transport states.
    if (!m->outgoing &&
        (receipt == DeliveryReceipt::QueuedOffline || receipt == DeliveryReceipt::Uploading))
    {
        return StatusCode::InvalidArgument;
    }
    m->receipt = receipt;
    m->queuedOutbox = (receipt == DeliveryReceipt::QueuedOffline);
    RefreshOutboxFlags();
    return Status::ok();
}

void TelegramChatController::RefreshOutboxFlags() noexcept
{
    for (std::size_t i = 0U; i < m_dialogCount; ++i)
    {
        m_dialogs[i].hasQueuedOutbox = false;
    }
    for (std::size_t i = 0U; i < m_messageCount; ++i)
    {
        if (auto* d =
                m_messages[i].queuedOutbox ? FindMutableDialog(m_messages[i].dialogId) : nullptr)
        {
            d->hasQueuedOutbox = true;
        }
    }
}

std::size_t TelegramChatController::SearchLocal(std::string_view queryUtf8,
                                                std::span<SearchMatch> outMatches) const noexcept
{
    if (queryUtf8.empty() || outMatches.empty())
    {
        return 0U;
    }
    std::size_t hits = 0U;
    for (std::size_t i = 0U; i < m_dialogCount && hits < outMatches.size(); ++i)
    {
        if (AsciiText::ContainsIgnoreCase(m_dialogs[i].title.view(), queryUtf8))
        {
            outMatches[hits++] = SearchMatch{m_dialogs[i].dialogId, 0LL, true};
        }
    }
    for (std::size_t i = 0U; i < m_messageCount && hits < outMatches.size(); ++i)
    {
        if (AsciiText::ContainsIgnoreCase(m_messages[i].text.view(), queryUtf8) ||
            AsciiText::ContainsIgnoreCase(m_messages[i].sender.view(), queryUtf8))
        {
            outMatches[hits++] =
                SearchMatch{m_messages[i].dialogId, m_messages[i].messageId, false};
        }
    }
    return hits;
}

} // namespace gbx::apps::telegram_communicator
