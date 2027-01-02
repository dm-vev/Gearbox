// Layer: Verification — synthetic client and server TLS application records over bare-metal TCP.
#pragma once
#include "TDeckBridgeInbox.hpp"
#include "TDeckMeshQueue.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"

namespace gbx::system_image
{
// Inject only synthetic application traffic keys. Stage 3 exercises the pinned handshake itself.
struct BridgePumpTestPeer
{
    static bool Checkpoint(TDeckBridgeSyncPump& pump) noexcept { return pump.SaveOutbox().is_ok(); }
    static void RebootOutbox(TDeckBridgeSyncPump& pump) noexcept
    {
        pump.m_services.Outbox().Clear();
        pump.m_nowMs = 0;
        pump.BindOutbox(*pump.m_disk, pump.m_diskBuffer);
    }
    static bool SplitHello(TDeckBridgeSyncPump& pump) noexcept
    {
        using namespace api::networking;
        std::array<std::uint8_t, 32> client{}, peer{};
        client.fill(19);
        peer.fill(33);
        Tls13Handshake server{};
        TlsRecordSession traffic{};
        std::array<std::uint8_t, 512> hello{}, flight{}, scratch{};
        pump.m_tlsRecord.Wipe();
        auto n = pump.m_tlsHandshake.BuildClientHello("bridge.local", client, client, hello);
        if (!n || !server.ServerProcessClientHello(std::span{hello}.first(*n), peer, peer, peer,
                                                   flight, scratch, traffic))
            return false;
        const auto size = foundation::read_big_endian_u16(flight.data() + 3);
        for (unsigned i = 0; i < size; ++i)
        {
            const std::array<std::uint8_t, 6> record{22, 3, 3, 0, 1, flight[5 + i]};
            if (!pump.ProcessInboundTcpPayload(record, pump.NowMs()).is_ok())
                return false;
        }
        return pump.m_tlsHandshake.State() == Tls13HandshakeState::ServerHelloProcessed;
    }
    static bool Start(TDeckBridgeSyncPump& pump, api::networking::TlsRecordSession& server,
                      std::uint64_t now) noexcept
    {
        std::array<std::uint8_t, 32> clientBytes{}, serverBytes{};
        clientBytes.fill(0x36);
        serverBytes.fill(0x71);
        return server.Initialize(clientBytes, serverBytes, false).is_ok() &&
               pump.m_tlsRecord.Initialize(clientBytes, serverBytes, true).is_ok() &&
               pump.SendHello(now).is_ok();
    }
};
} // namespace gbx::system_image
