// Gearbox6 OS — session lifecycle, bounded flight retransmission and TLS hello assembly.
#include "TDeckBridgeSyncPump.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include <cstring>
namespace gbx::system_image
{
namespace net = api::networking;
namespace fnd = foundation;
namespace sync_svc = bridge::svc;
using Code = fnd::StatusCode;
void TDeckBridgeSyncPump::UpdateWifiLink(bool connected, std::int8_t rssiDbm,
                                         net::Ipv4Address localIp,
                                         net::Ipv4Address gateway) noexcept
{
    const auto& prior = m_netif.Config();
    if (connected && m_wifiConnected && (prior.localIp != localIp || prior.gateway != gateway))
    {
        ResetTransport();
        const auto cfg = prior;
        m_netif = net::BareMetalNetif{cfg};
    }
    m_wifiConnected = connected;
    m_wifiRssiDbm = rssiDbm;
    if (!connected)
    {
        ResetTransport();
        m_netif = net::BareMetalNetif{};
        return;
    }
    net::NetifConfig cfg = m_netif.Config();
    cfg.localIp = localIp;
    cfg.gateway = gateway;
    m_netif.Configure(cfg);
}

void TDeckBridgeSyncPump::ResetTransport() noexcept
{
    ItemFailed(m_nowMs);
    m_lengths = {};
    m_repeats = 0;
    m_repeatAt = 0;
    m_pending = {};
    m_recordBytes = m_assemblyBytes = 0;
    m_pull = m_changes = 0;
    m_skipChanges = false;
    m_retryAt = 0;
    m_tcp = {};
    if (m_psramScratch.size() >= kTcpRxRingBytes)
    {
        m_tcp.AttachRxBuffer(m_psramScratch.first(kTcpRxRingBytes));
    }
    if (m_syncFsm.State() != sync_svc::BurstSyncState::Cooldown)
    {
        m_syncFsm.Reset(0);
    }
    m_bridgeConnected = m_tcpConnecting = false;
    m_tlsRecord.Wipe();
    m_tlsHandshake.Wipe();
}

void TDeckBridgeSyncPump::CloseTransport(std::uint64_t nowMs) noexcept
{
    m_nowMs = nowMs;
    if (m_bridgeConnected && !m_pending.entry && !m_pending.op.empty())
    {
        if (m_inbox)
            m_inbox->Report("Pull interrupted");
        m_prioritizeFlush = m_services.Outbox().PeekReady(nowMs) != nullptr;
    }
    if (m_linkTx && m_tcp.State() == net::TcpState::Established)
    {
        const auto fin = m_tcp.InitiateClose(nowMs, TxSegment());
        if (fin)
        {
            (void)m_linkTx(m_linkTxCtx, TxSegment().first(*fin));
        }
    }
    ResetTransport();
    // Completed bursts already have a deadline. Only an early failure needs a new one.
    if (m_syncFsm.State() != sync_svc::BurstSyncState::Cooldown)
    {
        m_retryAt = nowMs + m_syncFsm.Config().cooldownMs;
    }
}

// Retain exact TCP bytes (including the original TLS record) until cumulative acknowledgment.
// The largest flight is ClientFinished plus HELLO, followed by one outstanding request.
bool TDeckBridgeSyncPump::Outstanding(std::size_t slot) noexcept
{
    const auto length = m_lengths[slot];
    if (!length)
        return false;
    const auto* data = m_psramScratch.data() + kFlight + slot * 1024;
    const auto end = fnd::read_big_endian_u32(data + 4) + static_cast<std::uint32_t>(length - 20) +
                     ((data[13] & net::TcpFlags::kSyn) ? 1U : 0U);
    if (static_cast<std::uint32_t>(m_tcp.SendUnacked() - end) >= 0x80000000U)
        return true;
    m_lengths[slot] = 0;
    return false;
}

fnd::Status TDeckBridgeSyncPump::Transmit(bridge::Bytes segment, std::uint64_t nowMs) noexcept
{
    for (std::size_t i = 0; i < m_lengths.size(); ++i)
    {
        if (Outstanding(i))
            continue;
        auto buffer = m_psramScratch.subspan(kFlight + 1024 * i, 1024);
        if (segment.size() < 20 || segment.size() > buffer.size())
            return Code::InvalidArgument;
        std::memcpy(buffer.data(), segment.data(), segment.size());
        m_lengths[i] = static_cast<std::uint16_t>(segment.size());
        m_repeats = 0;
        m_repeatAt = nowMs + net::BareMetalTcpConnection::kRetransmitRtoMs;
        const auto st = m_linkTx(m_linkTxCtx, segment);
        return st.code() == Code::WouldBlock ? fnd::Status::ok() : st;
    }
    return Code::QueueFull;
}

bool TDeckBridgeSyncPump::RetrySegment(std::uint64_t nowMs) noexcept
{
    if (nowMs < m_repeatAt || !m_tcp.NeedsRetransmit(nowMs))
        return true;
    for (std::size_t i = 0; i < m_lengths.size(); ++i)
    {
        if (!Outstanding(i))
            continue;
        if (m_repeats == 3)
            return false;
        m_repeatAt = nowMs + (net::BareMetalTcpConnection::kRetransmitRtoMs << ++m_repeats);
        for (std::size_t j = i; j < m_lengths.size(); ++j)
        {
            if (!Outstanding(j))
                continue;
            const auto st =
                m_linkTx(m_linkTxCtx, m_psramScratch.subspan(kFlight + j * 1024, m_lengths[j]));
            if (!st.is_ok() && st.code() != Code::WouldBlock)
                return false;
        }
        break;
    }
    return true;
}

fnd::Status TDeckBridgeSyncPump::FeedHello(bridge::Bytes record) noexcept
{
    if (record[0] != 22 || record[1] != 3 || record[2] != 3)
        return Code::ProtocolError;
    auto buffer = m_psramScratch.subspan(kAssembly, kTx - kAssembly);
    auto bytes = record.subspan(Tls::kHeaderBytes);
    if (!m_assemblyBytes)
        std::memcpy(buffer.data(), record.data(), Tls::kHeaderBytes);
    auto body = buffer.subspan(Tls::kHeaderBytes);
    if (bytes.size() > body.size() - m_assemblyBytes)
        return Code::BufferTooSmall;
    std::memcpy(body.data() + m_assemblyBytes, bytes.data(), bytes.size());
    m_assemblyBytes += bytes.size();
    if (m_assemblyBytes < 4)
        return fnd::Status::ok();
    const auto expected = 4U + (fnd::read_big_endian_u32(body.data()) & 0x00FFFFFFU);
    if (body[0] != 2 || expected > body.size() || expected < m_assemblyBytes)
        return Code::MalformedPayload;
    if (expected != m_assemblyBytes)
        return fnd::Status::ok();
    fnd::write_big_endian_u16(buffer.data() + 3, static_cast<std::uint16_t>(expected));
    m_assemblyBytes = 0;
    return m_tlsHandshake.ProcessServerHello(buffer.first(Tls::kHeaderBytes + expected));
}
} // namespace gbx::system_image
