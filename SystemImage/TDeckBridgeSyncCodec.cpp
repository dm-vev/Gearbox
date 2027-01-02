/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckBridgeSyncCodec.cpp
 *
 * Fragmented TLS and GRBX streams, authenticated dispatch and response correlation.
 */

#include "TDeckBridgeAck.hpp"
#include "TDeckBridgeEndpoint.hpp"
#include "TDeckBridgeSyncPump.hpp"

#include <algorithm>
#include <array>

#include "gbx/Foundation/ByteOrder.hpp"
#include <cstring>

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace cmp = gbx::api::companion;
namespace net = gbx::api::networking;
namespace sync_svc = gbx::environment::companion_sync_service;

} // namespace

bool TDeckBridgeSyncPump::ParseIpv4(std::string_view text, net::Ipv4Address& ip) noexcept
{
    return bridge::ParseIpv4(text, ip);
}
bool TDeckBridgeSyncPump::DecodeSpkiPinBase64(std::string_view b64,
                                              net::SpkiSha256Digest& pin) noexcept
{
    return bridge::DecodeSpkiPinBase64(b64, pin);
}
void TDeckBridgeSyncPump::DrainTcp(std::uint64_t nowMs, std::uint64_t epoch, bool synced) noexcept
{
    if (m_psramScratch.size() < kMinPsramScratchBytes)
    {
        return;
    }
    const auto chunk = m_psramScratch.subspan(kTx + 2560, 512);
    while (const auto n = m_tcp.ReadAvailable(chunk))
    {
        if (!ProcessInboundTcpPayload(chunk.first(n), nowMs, epoch, synced).is_ok())
        {
            return;
        }
    }
    if (m_tcpConnecting &&
        (m_tcp.State() == net::TcpState::Closed || m_tcp.State() == net::TcpState::CloseWait))
    {
        CloseTransport(nowMs);
    }
}

fnd::Status TDeckBridgeSyncPump::ProcessInboundTcpPayload(bridge::Bytes bytes, std::uint64_t nowMs,
                                                          std::uint64_t epoch, bool synced) noexcept
{
    // Wi-Fi drains inbound packets before the pump tick. Late bytes from a completed
    // burst must not advance the cooldown or enter the next session.
    if (m_psramScratch.size() < kMinPsramScratchBytes || !m_linkTx || !m_syncFsm.IsRadioActive())
    {
        return fnd::StatusCode::InvalidState;
    }
    m_nowMs = nowMs;
    if (!m_syncFsm.Tick(nowMs).is_ok())
    {
        CloseTransport(nowMs);
        return fnd::StatusCode::TimedOut;
    }
    const auto record = m_psramScratch.subspan(kRecord, kPlain - kRecord);
    while (!bytes.empty())
    {
        const auto total = m_recordBytes < Tls::kHeaderBytes
                               ? Tls::kHeaderBytes
                               : Tls::kHeaderBytes + fnd::read_big_endian_u16(record.data() + 3);
        if (total > record.size() ||
            (m_recordBytes >= Tls::kHeaderBytes && total == Tls::kHeaderBytes))
        {
            CloseTransport(nowMs);
            return fnd::StatusCode::MalformedPayload;
        }
        const auto n = std::min(bytes.size(), total - m_recordBytes);
        std::memcpy(record.data() + m_recordBytes, bytes.data(), n);
        bytes = bytes.subspan(n);
        m_recordBytes += n;
        if (m_recordBytes == Tls::kHeaderBytes)
        {
            const auto declared = fnd::read_big_endian_u16(record.data() + 3);
            if (!declared || declared > Tls::kMaxPlaintextBytes + 1U + Tls::kTagBytes)
            {
                CloseTransport(nowMs);
                return fnd::StatusCode::MalformedPayload;
            }
        }
        if (m_recordBytes == total && total > Tls::kHeaderBytes)
        {
            m_recordBytes = 0;
            const auto st = OpenRecord(record.first(total), nowMs, epoch, synced);
            if (!st.is_ok())
            {
                CloseTransport(nowMs);
                return st;
            }
        }
    }
    return fnd::Status::ok();
}

fnd::Status TDeckBridgeSyncPump::OpenRecord(bridge::Bytes record, std::uint64_t nowMs,
                                            std::uint64_t epoch, bool synced) noexcept
{
    using State = net::Tls13HandshakeState;
    const auto plain = m_psramScratch.subspan(kPlain, kAssembly - kPlain);
    if (!m_tlsRecord.IsInitialized())
    {
        if (m_tlsHandshake.State() == State::ClientHelloSent)
        {
            return FeedHello(record);
        }
        const auto st = m_tlsHandshake.ProcessServerRecord(
            record, m_pinValidator, epoch, synced, false, plain,
            m_psramScratch.subspan(kAssembly, kTx - kAssembly), m_assemblyBytes);
        if (!st.is_ok() || m_tlsHandshake.State() != State::ServerFinishedVerified)
        {
            return st;
        }
        if (m_assemblyBytes || !HasAuthToken())
        {
            return fnd::StatusCode::AuthenticationFailed;
        }
        const auto n = m_tlsHandshake.BuildClientFinished(TxRecord(), m_tlsRecord);
        if (!n)
        {
            return n.error();
        }
        const auto sent = SendSegment(TxRecord().first(*n), nowMs);
        return sent.is_ok() ? SendHello(nowMs) : sent;
    }
    net::TlsContentType type{};
    const auto n = m_tlsRecord.OpenRecord(record, type, plain);
    if (!n)
    {
        return n.error();
    }
    if (type == net::TlsContentType::Handshake)
    {
        return fnd::Status::ok();
    }
    if (type != net::TlsContentType::ApplicationData)
    {
        return fnd::StatusCode::ProtocolError;
    }
    return FeedFrames(plain.first(*n), nowMs);
}

fnd::Status TDeckBridgeSyncPump::FeedFrames(bridge::Bytes bytes, std::uint64_t nowMs) noexcept
{
    using Frame = cmp::BridgeFrameCodec;
    const auto frame = m_psramScratch.subspan(kAssembly, Frame::kMaxFrameBytes);
    while (!bytes.empty())
    {
        const auto total = m_assemblyBytes < Frame::kHeaderBytes
                               ? Frame::kHeaderBytes
                               : Frame::EncodedSize(fnd::read_little_endian_u32(frame.data() + 12));
        if (total > frame.size() || total < m_assemblyBytes)
        {
            return fnd::StatusCode::MalformedPayload;
        }
        const auto n = std::min(bytes.size(), total - m_assemblyBytes);
        std::memcpy(frame.data() + m_assemblyBytes, bytes.data(), n);
        bytes = bytes.subspan(n);
        m_assemblyBytes += n;
        if (m_assemblyBytes == Frame::kHeaderBytes)
        {
            if (fnd::read_little_endian_u32(frame.data()) != Frame::kMagic ||
                fnd::read_little_endian_u16(frame.data() + 4) != Frame::kVersion ||
                !Frame::IsValidMessageType(fnd::read_little_endian_u16(frame.data() + 6)) ||
                fnd::read_little_endian_u32(frame.data() + 12) > Frame::kMaxPayloadBytes)
            {
                return fnd::StatusCode::MalformedPayload;
            }
        }
        else if (m_assemblyBytes == total)
        {
            m_assemblyBytes = 0;
            const auto decoded = Frame::Decode(frame.first(total));
            if (!decoded)
            {
                return decoded.error();
            }
            if (auto st = Dispatch(*decoded, nowMs); !st.is_ok())
            {
                return st;
            }
        }
    }
    return fnd::Status::ok();
}

fnd::Status TDeckBridgeSyncPump::Dispatch(const cmp::BridgeFrame& frame,
                                          std::uint64_t nowMs) noexcept
{
    using bridge::Type;
    auto& q = m_pending;
    if (q.op.empty() || frame.seqId != q.sequence)
    {
        return fnd::StatusCode::ProtocolError;
    }
    if (!m_bridgeConnected)
    {
        constexpr std::string_view banner = "GBX-BRIDGE-V1";
        if (q.op != "hello" || frame.msgType != Type::HelloAck ||
            frame.payload.size() != banner.size() ||
            std::memcmp(frame.payload.data(), banner.data(), banner.size()) != 0)
        {
            if (m_inbox)
                m_inbox->Report("Bridge auth failed");
            return fnd::StatusCode::AuthenticationFailed;
        }
        const auto st = m_syncFsm.OnConnected(nowMs);
        m_bridgeConnected = st.is_ok();
        q = {};
        if (m_prioritizeFlush && m_bridgeConnected)
        {
            m_prioritizeFlush = false;
            if (m_services.Outbox().PeekReady(nowMs))
                return m_syncFsm.OnDeltasSynced(nowMs);
        }
        return st;
    }
    if (!m_inbox)
    {
        return fnd::StatusCode::InvalidState;
    }
    if (frame.msgType == Type::OutboxAck)
    {
        if (q.op == "auth_control")
            return AcceptControl(frame.payload);
        bridge::Ack ack{};
        if (!bridge::DecodeAck(frame.payload, ack) || (!ack.op.empty() && ack.op != q.op) ||
            (ack.ok && q.entry &&
             (!ack.receipt || ack.client != q.client || ack.mailUid != (q.op == "mail_send"))) ||
            (ack.ok && ack.next != UINT64_MAX &&
             (ack.next < q.after || (q.count && ack.next == q.after) ||
              (!q.count && ack.next != q.after))) ||
            (ack.ok && (ack.op != q.op || q.data == Type::AiChunk ||
                        (!q.entry && q.data != Type::OutboxAck && ack.count != q.count) ||
                        (q.op == "rss_add_feed" && (!ack.remote || ack.receipt)))))
        {
            return fnd::StatusCode::ProtocolError;
        }
        return FinishRequest(ack, nowMs);
    }
    if (frame.msgType != q.data)
    {
        return fnd::StatusCode::ProtocolError;
    }
    if (const auto st = m_inbox->Receive(q, frame.payload, nowMs); !st.is_ok())
    {
        return st;
    }
    if (q.finalChunk)
    {
        return FinishRequest({q.op, 0, 0, true}, nowMs);
    }
    return fnd::Status::ok();
}

fnd::Status TDeckBridgeSyncPump::FinishRequest(const bridge::Ack& ack, std::uint64_t nowMs) noexcept
{
    const auto q = m_pending;
    if (ack.ok)
    {
        if (q.entry)
        {
            // Commit the receipt before changing the app cache or retiring its source.
            // After a restart, the entry can only be reconciled locally.
            if (!m_services.Outbox().Confirm(q.entry, ack.remote))
                return fnd::StatusCode::NotFound;
            m_confirming = q.entry;
            m_pending = {};
            (void)SaveOutbox();
        }
        if (auto st = m_inbox->Complete(q, ack, nowMs); !st.is_ok())
            return st;
    }
    else
    {
        if (q.entry)
            ItemFailed(nowMs, true);
        else
            m_inbox->Failed(q);
        if (!ack.error.empty() && (!q.entry || m_services.Outbox().FindById(q.entry)))
        {
            if (ack.error == "token_budget_exceeded")
                m_inbox->Report("AI budget exceeded");
            else if (ack.error == "ai_error")
                m_inbox->Report("AI service rejected");
            else
                m_inbox->Report("Server rejected");
        }
    }
    m_pending = {};
    if (q.entry)
    {
        if (!ack.ok)
            return fnd::Status::ok();
        if (m_dirty || !m_inbox->FlushCache())
        {
            m_diskRetry = nowMs + 5000;
            return fnd::Status::ok();
        }
        const auto st = m_syncFsm.OnItemAcked(q.entry, nowMs);
        if (!st.is_ok())
            return st;
        m_confirming = 0;
        return SaveOutbox();
    }
    if (q.data == bridge::Type::OutboxAck)
    {
        m_skipChanges = !ack.ok;
        if (ack.ok && q.op == "rss_add_feed")
        {
            if (!RequestRssRefresh(q.localFeed).is_ok())
                m_inbox->Report("RSS refresh full");
        }
        return fnd::Status::ok();
    }
    if (q.refresh)
    {
        --m_rssRefreshCount;
        for (unsigned i = 0; i < m_rssRefreshCount; ++i)
            m_refresh[i] = m_refresh[i + 1];
        if (!SaveRefresh().is_ok())
            m_inbox->Report("RSS queue write failed");
    }
    ++m_pull;
    return fnd::Status::ok();
}
} // namespace gbx::system_image
