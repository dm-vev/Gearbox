// Layer: Verification — synthetic client and server TLS application records over bare-metal TCP.
#pragma once
#include "TDeckBridgeInbox.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"

namespace gbx::system_image
{
// Inject only synthetic application traffic keys. Stage 3 exercises the pinned handshake itself.
struct BridgePumpTestPeer
{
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
