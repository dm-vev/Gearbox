/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   TelegramSyncBackend.cpp
 *
 * Live Telegram CBOR dialog sync, 320x240 image preview parser, and offline outbox queuing.
 */

#include "gbx/Environment/CompanionSyncService/TelegramMailBackends.hpp"

#include "gbx/Api/Companion/CborMiniCodec.hpp"

namespace gbx::environment::companion_sync_service
{
namespace fnd = foundation;
using api::companion::BridgeFrameCodec;
using api::companion::BridgeMessageType;
using api::companion::CborReader;
using api::companion::CborWriter;

fnd::Expected<std::size_t>
TelegramSyncBackend::BuildListDialogsFrame(std::uint32_t seqId, bool filterFolder,
                                           std::uint32_t folderId,
                                           std::span<std::uint8_t> outFrame) noexcept
{
    std::array<std::uint8_t, 96U> cbor{};
    CborWriter w{cbor};
    const bool ok =
        w.WriteMapHeader(filterFolder ? 2U : 1U).is_ok() && w.WriteText("op").is_ok() &&
        w.WriteText("tg_list_dialogs").is_ok() &&
        (!filterFolder || (w.WriteText("folder_id").is_ok() && w.WriteUInt(folderId).is_ok()));
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    return BridgeFrameCodec::Encode(BridgeMessageType::OutboxPush, seqId, w.WrittenSpan(),
                                    outFrame);
}

fnd::Expected<std::size_t>
TelegramSyncBackend::BuildSendMessageFrame(std::uint32_t seqId, std::uint64_t dialogId,
                                           std::string_view text, std::string_view clientMsgId,
                                           std::span<std::uint8_t> outFrame) noexcept
{
    if (text.empty())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    std::array<std::uint8_t, 384U> cbor{};
    CborWriter w{cbor};
    const bool ok = w.WriteMapHeader(4U).is_ok() && w.WriteText("op").is_ok() &&
                    w.WriteText("tg_send").is_ok() && w.WriteText("dialog_id").is_ok() &&
                    w.WriteUInt(dialogId).is_ok() && w.WriteText("text").is_ok() &&
                    w.WriteText(text).is_ok() && w.WriteText("client_msg_id").is_ok() &&
                    w.WriteText(clientMsgId).is_ok();
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    return BridgeFrameCodec::Encode(BridgeMessageType::OutboxPush, seqId, w.WrittenSpan(),
                                    outFrame);
}

fnd::Expected<std::size_t>
TelegramSyncBackend::BuildMediaPreviewFrame(std::uint32_t seqId, std::uint64_t dialogId,
                                            std::uint64_t messageId,
                                            std::span<std::uint8_t> outFrame) noexcept
{
    std::array<std::uint8_t, 96U> cbor{};
    CborWriter w{cbor};
    const bool ok = w.WriteMapHeader(3U).is_ok() && w.WriteText("op").is_ok() &&
                    w.WriteText("tg_media_preview").is_ok() && w.WriteText("dialog_id").is_ok() &&
                    w.WriteUInt(dialogId).is_ok() && w.WriteText("message_id").is_ok() &&
                    w.WriteUInt(messageId).is_ok();
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    return BridgeFrameCodec::Encode(BridgeMessageType::OutboxPush, seqId, w.WrittenSpan(),
                                    outFrame);
}

fnd::Expected<std::size_t>
TelegramSyncBackend::BuildPullDigestsFrame(std::uint32_t seqId, std::uint64_t sinceMessageId,
                                           std::uint16_t limit, std::span<std::uint8_t> outFrame,
                                           std::uint64_t after) noexcept
{
    std::array<std::uint8_t, 96U> cbor{};
    CborWriter w{cbor};
    const bool ok =
        w.WriteMapHeader(after == UINT64_MAX ? 2U : 3U).is_ok() &&
        w.WriteText("since_message_id").is_ok() && w.WriteUInt(sinceMessageId).is_ok() &&
        w.WriteText("limit").is_ok() && w.WriteUInt(limit).is_ok() &&
        (after == UINT64_MAX || (w.WriteText("after").is_ok() && w.WriteUInt(after).is_ok()));
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    return BridgeFrameCodec::Encode(BridgeMessageType::TelegramDigest, seqId, w.WrittenSpan(),
                                    outFrame);
}

fnd::Expected<TelegramMediaMeta>
TelegramSyncBackend::ParseMediaPreviewAck(std::span<const std::uint8_t> ackCborPayload,
                                          std::uint64_t dialogId, std::uint64_t messageId) noexcept
{
    CborReader r{ackCborPayload};
    const auto pairs = r.ReadMapHeader();
    if (!pairs.has_value())
    {
        return fnd::unexpected(pairs.error());
    }
    TelegramMediaMeta meta{};
    bool okFlag = false;
    for (std::size_t i = 0U; i < *pairs; ++i)
    {
        const auto k = r.ReadText();
        if (!k.has_value())
        {
            return fnd::unexpected(k.error());
        }
        if (*k == "ok")
        {
            const auto b = r.ReadBool();
            if (!b.has_value())
            {
                return fnd::unexpected(b.error());
            }
            okFlag = *b;
        }
        else if (*k == "width" || *k == "height" || *k == "byte_len")
        {
            const auto v = r.ReadUInt();
            if (!v.has_value())
            {
                return fnd::unexpected(v.error());
            }
            if (*k == "width")
            {
                if (*v > 320U)
                {
                    return fnd::unexpected(fnd::Status{fnd::StatusCode::OutOfRange});
                }
                meta.width = static_cast<std::uint16_t>(*v);
            }
            else if (*k == "height")
            {
                if (*v > 240U)
                {
                    return fnd::unexpected(fnd::Status{fnd::StatusCode::OutOfRange});
                }
                meta.height = static_cast<std::uint16_t>(*v);
            }
            else
            {
                meta.byteLen = static_cast<std::uint32_t>(*v);
            }
        }
        else if (*k == "sha256")
        {
            const auto s = r.ReadText();
            if (!s.has_value() || !meta.sha256Hex.assign(*s))
            {
                return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
            }
        }
        else if (const auto st = r.SkipValue(); !st.is_ok())
        {
            return fnd::unexpected(st);
        }
    }
    if (!okFlag)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::ProtocolError});
    }
    static_cast<void>(meta.sdAttachmentPath.assign(kMediaDir));
    static_cast<void>(meta.sdAttachmentPath.append_unsigned(dialogId));
    static_cast<void>(meta.sdAttachmentPath.append_char('_'));
    static_cast<void>(meta.sdAttachmentPath.append_unsigned(messageId));
    static_cast<void>(meta.sdAttachmentPath.append(".rgb565"));
    return meta;
}

fnd::Expected<std::uint64_t> TelegramSyncBackend::QueueOfflineSend(OfflineOutboxStore& outbox,
                                                                   std::uint64_t dialogId,
                                                                   std::string_view text,
                                                                   std::string_view clientMsgId,
                                                                   std::uint64_t nowMs) noexcept
{
    std::array<std::uint8_t, OutboxEntry::kMaxPayloadBytes> cbor{};
    CborWriter w{cbor};
    const bool ok = w.WriteMapHeader(4U).is_ok() && w.WriteText("op").is_ok() &&
                    w.WriteText("tg_send").is_ok() && w.WriteText("dialog_id").is_ok() &&
                    w.WriteUInt(dialogId).is_ok() && w.WriteText("text").is_ok() &&
                    w.WriteText(text).is_ok() && w.WriteText("client_msg_id").is_ok() &&
                    w.WriteText(clientMsgId).is_ok();
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    return outbox.Enqueue(OutboxEntryKind::TelegramReply, w.WrittenSpan(), nowMs);
}

} // namespace gbx::environment::companion_sync_service
