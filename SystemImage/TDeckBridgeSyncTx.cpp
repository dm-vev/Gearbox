/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckBridgeSyncTx.cpp
 *
 * Encrypted `GRBX` frame transmission, initial sync pull (`TelegramDigest`,
 * `MailDigest`, `RssItem`), and typed outbox encoding (`AiChunk` / `tg_send`)
 * for `TDeckBridgeSyncPump`.
 */

#include "TDeckBridgeSyncPump.hpp"

#include <array>

#include "gbx/Api/Companion/BridgeMessageCodec.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace cmp = gbx::api::companion;
namespace net = gbx::api::networking;
namespace sync_svc = gbx::environment::companion_sync_service;

void EncodeTelegramSendJson(std::span<const std::uint8_t> raw, std::span<std::uint8_t> out,
                            std::size_t& outLen) noexcept
{
    fnd::BinaryReader r{raw};
    const auto dialogId = r.ReadU32();
    const auto msgId = r.ReadU32();
    if (!dialogId.has_value() || !msgId.has_value())
    {
        outLen = 0U;
        return;
    }
    const auto txt = raw.subspan(8U);
    fnd::BufferWriter bw{std::span<char>{reinterpret_cast<char*>(out.data()), out.size()}};
    bw.write("{\"op\":\"tg_send\",\"dialog_id\":")
        .write_u64(dialogId.value())
        .write(",\"text\":\"");
    for (const std::uint8_t ch : txt)
    {
        if (ch == '"' || ch == '\\')
        {
            bw.write_char('\\');
        }
        if (ch >= 0x20U)
        {
            bw.write_char(static_cast<char>(ch));
        }
    }
    bw.write("\"}");
    outLen = bw.size();
}

} // namespace

fnd::Status TDeckBridgeSyncPump::SendBridgeFrame(cmp::BridgeMessageType msgType,
                                                 std::span<const std::uint8_t> payload,
                                                 std::uint64_t nowMs) noexcept
{
    if (!m_tlsRecord.IsInitialized() || m_linkTx == nullptr ||
        m_psramScratch.size() < kMinPsramScratchBytes)
    {
        return fnd::StatusCode::InvalidState;
    }
    auto grbxOut = m_psramScratch.subspan(kTcpRxRingBytes + 256U, 512U);
    auto tlsOut = m_psramScratch.subspan(kTcpRxRingBytes + 1792U, 1024U);
    auto tcpOut = m_psramScratch.subspan(kTcpRxRingBytes + 768U, 1024U);
    const auto frameLen = cmp::BridgeFrameCodec::Encode(msgType, m_nextSeqId++, payload, grbxOut);
    const auto sealedLen =
        frameLen.has_value() ? m_tlsRecord.SealRecord(net::TlsContentType::ApplicationData,
                                                      grbxOut.subspan(0U, frameLen.value()), tlsOut)
                             : fnd::Expected<std::size_t>(fnd::unexpected(frameLen.error()));
    const auto segLen =
        sealedLen.has_value()
            ? m_tcp.BuildDataSegment(tlsOut.subspan(0U, sealedLen.value()), nowMs, tcpOut)
            : fnd::Expected<std::size_t>(fnd::unexpected(sealedLen.error()));
    return segLen.has_value() ? m_linkTx(m_linkTxCtx, tcpOut.subspan(0U, segLen.value()))
                              : segLen.error();
}

fnd::Status TDeckBridgeSyncPump::SendControlJson(std::string_view json,
                                                 std::uint64_t nowMs) noexcept
{
    if (!m_bridgeConnected || !m_helloAcked)
    {
        m_syncPullRequested = true;
        return fnd::StatusCode::DeviceOffline;
    }
    return SendBridgeFrame(
        cmp::BridgeMessageType::OutboxPush,
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(json.data()),
                                      json.size()},
        nowMs);
}

void TDeckBridgeSyncPump::RequestSyncNow() noexcept
{
    m_syncPullRequested = true;
    if (m_bridgeConnected && m_helloAcked)
    {
        RequestInitialSyncPull(m_lastNowMs);
        (void)SendControlJson("{\"op\":\"tg_auth_status\"}", m_lastNowMs);
    }
}

void TDeckBridgeSyncPump::RequestInitialSyncPull(std::uint64_t nowMs) noexcept
{
    constexpr std::string_view kTgPull = "{\"since_message_id\":0,\"limit\":16}";
    constexpr std::string_view kMailPull =
        "{\"account_id\":1,\"since_uid\":0,\"limit\":16,\"folder\":\"INBOX\"}";
    constexpr std::string_view kRssPull = "{\"since_article_id\":0,\"limit\":16}";
    const auto sendStr = [&](cmp::BridgeMessageType t, std::string_view s) noexcept
    {
        (void)SendBridgeFrame(t,
                              std::span<const std::uint8_t>{
                                  reinterpret_cast<const std::uint8_t*>(s.data()), s.size()},
                              nowMs);
    };
    sendStr(cmp::BridgeMessageType::TelegramDigest, kTgPull);
    sendStr(cmp::BridgeMessageType::MailDigest, kMailPull);
    sendStr(cmp::BridgeMessageType::RssItem, kRssPull);
}

void TDeckBridgeSyncPump::FlushPendingOutbox(std::uint64_t nowMs) noexcept
{
    if (!m_tlsRecord.IsInitialized() || !m_helloAcked ||
        m_psramScratch.size() < kMinPsramScratchBytes)
    {
        return;
    }
    const auto* item = m_syncFsm.NextPendingToFlush(nowMs);
    if (item == nullptr)
    {
        (void)m_syncFsm.CompleteFlushIfEmpty(nowMs);
        return;
    }
    cmp::BridgeMessageType msgType = cmp::BridgeMessageType::OutboxPush;
    std::array<std::uint8_t, 520U> encoded{};
    std::span<const std::uint8_t> payload = item->PayloadSpan();
    if (item->kind == sync_svc::OutboxEntryKind::AiPrompt && payload.size() >= 8U)
    {
        fnd::BinaryReader r{payload};
        const auto promptId = r.ReadU32();
        const auto preset = r.ReadU32();
        const auto txt = payload.subspan(8U);
        cmp::AiChunkMessage req{};
        req.requestId = promptId.has_value() ? promptId.value() : 0U;
        (void)preset;
        req.chunkIndex = 0U;
        req.isFinal = true;
        (void)req.tokenText.assign(
            std::string_view{reinterpret_cast<const char*>(txt.data()), txt.size()});
        if (const auto enc = cmp::BridgeMessageCodec::EncodeAiChunk(req, encoded); enc.has_value())
        {
            msgType = cmp::BridgeMessageType::AiChunk;
            payload = std::span<const std::uint8_t>{encoded.data(), enc.value()};
        }
    }
    else if (item->kind == sync_svc::OutboxEntryKind::TelegramReply && payload.size() >= 8U)
    {
        std::size_t jsonLen = 0U;
        EncodeTelegramSendJson(payload, encoded, jsonLen);
        payload = std::span<const std::uint8_t>{encoded.data(), jsonLen};
    }
    if (SendBridgeFrame(msgType, payload, nowMs).is_ok())
    {
        m_inFlightEntryId = item->id;
    }
    else
    {
        (void)m_syncFsm.OnItemFailed(item->id, nowMs);
    }
}

} // namespace gbx::system_image
