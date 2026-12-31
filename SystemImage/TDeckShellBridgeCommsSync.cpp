/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeCommsSync.cpp
 *
 * Inbound `CompanionBridge` (`TelegramDigest`, `MailDigest`, `RssItem`,
 * `AiChunk`) and LoRa `MeshDaemon::PopReceivedMessage` dispatch wiring live
 * incoming data directly into the Layer 4 app models and `/sd/cache/` checkpoints.
 */

#include "TDeckBridgeControlParse.hpp"
#include "TDeckOsServices.hpp"
#include "TDeckShellBridgeCommsState.hpp"

#include "gbx/Api/Companion/BridgeMessageCodec.hpp"
#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"

namespace gbx::system_image
{
namespace
{

namespace cmp = gbx::api::companion;
namespace ds = gbx::apps::desktop_shell;
namespace tg = gbx::apps::telegram_communicator;
namespace mail_ns = gbx::apps::mail_client;
namespace mr = gbx::api::mesh_radio;

void IngestTelegram(ShellBridgeCommsState& c, std::span<const std::uint8_t> pay) noexcept
{
    const auto msg = cmp::BridgeMessageCodec::DecodeTelegramDigest(pay);
    if (!msg.has_value())
    {
        return;
    }
    const auto did = static_cast<std::int64_t>(msg->dialogId);
    if (c.telegramCtrl.FindDialog(did) == nullptr)
    {
        (void)c.telegramCtrl.AddDialog(did, 0U, tg::DialogKind::DirectUser, msg->sender.view());
    }
    if ((msg->flags & cmp::TelegramDigestMessage::kFlagOutgoing) != 0U)
    {
        (void)c.telegramCtrl.QueueOutgoing(did, msg->preview.view());
    }
    else
    {
        (void)c.telegramCtrl.IngestIncoming(did, msg->sender.view(), msg->preview.view());
        if (auto* os = TDeckOsServices::Active(); os != nullptr)
            os->PublishNotification(
                "telegram", msg->sender.view(), msg->preview.view(),
                environment::notification_center_service::AlertPriority::PriorityDirect, 0ULL);
    }
    if (c.telegram.SaveState(c.scratchEnv).is_ok())
    {
        ++c.commsVersion;
    }
    else
    {
        ++c.commsVersion;
    }
}

void IngestMail(ShellBridgeCommsState& c, std::span<const std::uint8_t> pay) noexcept
{
    const auto msg = cmp::BridgeMessageCodec::DecodeMailDigest(pay);
    if (!msg.has_value())
    {
        return;
    }
    mail_ns::MailMessage item{};
    item.folder = mail_ns::MailFolder::Inbox;
    item.timestampMs = msg->timestampUtcSec * 1000ULL;
    item.flags = ((msg->flags & cmp::MailDigestMessage::kFlagSeen) != 0U)
                     ? static_cast<std::uint8_t>(mail_ns::MailFlag::Read)
                     : 0U;
    if ((msg->flags & cmp::MailDigestMessage::kFlagFlagged) != 0U)
    {
        item.flags |= static_cast<std::uint8_t>(mail_ns::MailFlag::Flagged);
    }
    (void)item.sender.assign(msg->sender.view());
    (void)item.subject.assign(msg->subject.view());
    (void)item.snippet.assign(msg->snippet.view());
    (void)c.mailModel.AddMessage(item);
    if (auto* os = TDeckOsServices::Active(); os != nullptr)
        os->PublishNotification("mail", msg->sender.view(), msg->subject.view(),
                                environment::notification_center_service::AlertPriority::Normal,
                                item.timestampMs);
    if (c.mail.SaveState(c.scratchEnv).is_ok())
    {
        ++c.commsVersion;
    }
    else
    {
        ++c.commsVersion;
    }
}

void IngestRss(ShellBridgeCommsState& c, std::span<const std::uint8_t> pay) noexcept
{
    const auto msg = cmp::BridgeMessageCodec::DecodeRssItem(pay);
    if (!msg.has_value())
    {
        return;
    }
    std::uint32_t fid = static_cast<std::uint32_t>(msg->feedId);
    if (c.rssStore.FindFeed(fid) == nullptr)
    {
        const auto sub = c.rssStore.SubscribeFeed("Bridge RSS", msg->url.view());
        fid = sub.has_value() ? sub.value() : fid;
    }
    (void)c.rssStore.PushArticle(fid, msg->title.view(), msg->summary.view(),
                                 msg->publishedUtcSec * 1000ULL);
    if (c.rss.SaveState(c.scratchEnv).is_ok())
    {
        ++c.commsVersion;
    }
    else
    {
        ++c.commsVersion;
    }
}

void IngestAiChunk(ShellBridgeCommsState& c, std::span<const std::uint8_t> pay,
                   std::uint64_t nowMs) noexcept
{
    const auto msg = cmp::BridgeMessageCodec::DecodeAiChunk(pay);
    if (!msg.has_value())
    {
        return;
    }
    if (!c.aiModel.IsStreaming())
    {
        (void)c.aiModel.BeginAssistantStream(nowMs);
    }
    if (!msg->tokenText.empty())
    {
        const auto tok = apps::ai_assistant::AiSessionModel::EstimateTokens(msg->tokenText.view());
        (void)c.aiModel.AppendStreamChunk(msg->tokenText.view(), tok);
    }
    if (msg->isFinal)
    {
        (void)c.aiModel.FinishAssistantStream();
    }
    if (c.ai.SaveState(c.scratchEnv).is_ok())
    {
        ++c.commsVersion;
    }
    else
    {
        ++c.commsVersion;
    }
}

void OnInboundBridgeFrame(void* ctx, cmp::BridgeMessageType msgType,
                          std::span<const std::uint8_t> payload, std::uint64_t nowMs) noexcept
{
    auto* c = static_cast<ShellBridgeCommsState*>(ctx);
    if (c == nullptr)
    {
        return;
    }
    if (msgType == cmp::BridgeMessageType::TelegramDigest)
    {
        IngestTelegram(*c, payload);
    }
    else if (msgType == cmp::BridgeMessageType::MailDigest)
    {
        IngestMail(*c, payload);
    }
    else if (msgType == cmp::BridgeMessageType::RssItem)
    {
        IngestRss(*c, payload);
    }
    else if (msgType == cmp::BridgeMessageType::AiChunk)
    {
        IngestAiChunk(*c, payload, nowMs);
    }
    else if (msgType == cmp::BridgeMessageType::OutboxAck)
    {
        bool matched = false;
        const bool newlyAuth = detail::ParseTelegramAuthAck(payload, c->tgAuth, matched);
        if (matched)
        {
            ++c->commsVersion;
            if (newlyAuth)
            {
                c->bridgeSync.RequestInitialSyncPull(nowMs);
            }
        }
    }
}

} // namespace

namespace detail
{

void AttachCommsInbound(ShellBridgeCommsState& comms, TDeckBridgeSyncPump& bridge) noexcept
{
    bridge.AttachInboundCallback(&OnInboundBridgeFrame, &comms);
}

void RefreshCommsBridgeState(ShellBridgeCommsState& comms, ds::DesktopShellLiveContext& ctx,
                             std::uint64_t nowMs) noexcept
{
    environment::mesh_radio_service::MeshReceivedText rx{};
    bool meshUpdated = false;
    for (int i = 0; i < 8 && comms.services.Mesh().PopReceivedMessage(rx); ++i)
    {
        mr::NodeRecord rec{};
        rec.identity = mr::NodeIdentity::from_node_number32(rx.senderNode32);
        rec.protocol = rx.protocol;
        rec.last_rssi_dbm = rx.rssiDbm;
        rec.last_snr_quarter_db = rx.snrQuarterDb;
        rec.hops_away = rx.hops;
        (void)comms.meshCtrl.UpsertNode(rec);
        std::array<std::uint8_t, 256U> wire{};
        const auto txt = rx.utf8Text.view();
        const auto raw = std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(txt.data()), txt.size()};
        const auto enc =
            (rx.protocol == mr::MeshProtocolKind::MeshCore)
                ? mr::MeshCoreCodec::EncodeDirectWire(rx.senderNode32, 0xFFFFFFFFU, rx.packetId,
                                                      txt, false, false, wire)
                : mr::MeshtasticCodec::EncodePortWire(
                      rx.senderNode32, 0xFFFFFFFFU, rx.packetId, rx.hops, false,
                      mr::MeshtasticCodec::kPortTextMessage, raw, true, wire);
        if (enc.has_value())
        {
            (void)comms.meshCtrl.IngestWireMessage(
                rx.protocol, std::span<const std::uint8_t>{wire.data(), enc.value()}, nowMs);
            if (auto* os = TDeckOsServices::Active(); os != nullptr)
                os->PublishNotification(
                    "mesh", "LoRa Mesh", txt,
                    environment::notification_center_service::AlertPriority::PriorityDirect, nowMs);
            meshUpdated = true;
        }
    }
    if (meshUpdated)
    {
        if (comms.mesh.SaveState(comms.scratchEnv, comms.scratchWork).is_ok())
        {
            ++comms.commsVersion;
        }
        else
        {
            ++comms.commsVersion;
        }
    }
    ctx.bridgeStatus.commsVersion = comms.commsVersion;
    ctx.telegramAuth = comms.tgAuth;
}

} // namespace detail
} // namespace gbx::system_image
