/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   SshDiagBackend.hpp
 *
 * SSH-2.0 RFC 4253 client transport with X25519/Ed25519 auth plus ICMP/HTTP diagnostics.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Networking/BareMetalDhcpDns.hpp"
#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Api/Networking/HttpWireCodec.hpp"
#include "gbx/Api/Networking/X25519Agreement.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::companion_sync_service
{

// Vault key lookup interface for SSH public-key authentication (Layer 3 boundary).
class ISshVaultKeyProvider
{
public:
    virtual ~ISshVaultKeyProvider() = default;

    [[nodiscard]] virtual foundation::Status
    LoadEd25519PublicKey(std::string_view keySlotName,
                         std::span<std::uint8_t, 32U> outPublicKey) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    SignChallenge(std::string_view keySlotName, std::span<const std::uint8_t> challenge,
                  std::span<std::uint8_t, 64U> outSignature) noexcept = 0;
};

enum class SshTransportState : std::uint8_t
{
    BannerWait = 0U,
    KexInit = 1U,
    AuthPending = 2U,
    Authenticated = 3U,
    ChannelOpen = 4U,
    Closed = 5U,
};

// RFC 4253 SSH-2.0 client transport state machine (banner, binary packet framing,
// curve25519-sha256 key exchange, and Vault-backed Ed25519 public-key authentication).
class SshClientTransport
{
public:
    static constexpr std::string_view kClientBanner = "SSH-2.0-Gearbox6_1.0\r\n";
    static constexpr std::uint8_t kMsgKexEcdhInit = 30U;
    static constexpr std::uint8_t kMsgUserAuthRequest = 50U;
    static constexpr std::uint8_t kMsgUserAuthFailure = 51U;
    static constexpr std::uint8_t kMsgUserAuthSuccess = 52U;
    static constexpr std::uint8_t kMsgChannelData = 94U;

    SshClientTransport() noexcept = default;
    ~SshClientTransport() noexcept;

    [[nodiscard]] SshTransportState State() const noexcept { return m_state; }
    [[nodiscard]] std::span<const std::uint8_t, 32U> SessionId() const noexcept
    {
        return m_sessionId;
    }

    [[nodiscard]] foundation::Status AcceptServerBanner(std::string_view bannerLine) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeBinaryPacket(std::span<const std::uint8_t> payload,
                       std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<std::span<const std::uint8_t>>
    DecodeBinaryPacket(std::span<const std::uint8_t> packet) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    BuildKexInitPacket(std::span<const std::uint8_t, 32U> ephemeralPrivate,
                       std::span<std::uint8_t> outPacket) noexcept;

    [[nodiscard]] foundation::Status
    CompleteKexServerReply(std::span<const std::uint8_t, 32U> serverEphemeralPub,
                           std::span<const std::uint8_t> exchangeTranscript) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    BuildVaultPublicKeyAuthPacket(std::string_view username, std::string_view vaultKeySlot,
                                  ISshVaultKeyProvider& vault,
                                  std::span<std::uint8_t> outPacket) noexcept;

    [[nodiscard]] foundation::Status
    AcceptUserAuthReply(std::span<const std::uint8_t> packet) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    BuildChannelDataPacket(std::uint32_t channelId, std::span<const std::uint8_t> data,
                           std::span<std::uint8_t> outPacket) noexcept;

    void Wipe() noexcept;

private:
    SshTransportState m_state{SshTransportState::BannerWait};
    std::array<std::uint8_t, 32U> m_localPrivate{};
    std::array<std::uint8_t, 32U> m_sessionId{};
    std::array<std::uint8_t, 32U> m_sharedSecret{};
};

struct PingDiagResult
{
    bool matched{false};
    std::uint16_t sequence{0U};
    std::uint64_t rttMs{0ULL};
};

struct HttpProbeResult
{
    std::uint16_t statusCode{0U};
    std::size_t bodyBytes{0U};
};

// Network diagnostics toolkit (ICMP ping, DNS A-record query/parse, HTTP/1.1 GET probe).
class NetworkDiagnostics
{
public:
    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildPingRequest(std::uint16_t ident, std::uint16_t seq, std::uint64_t sentAtMs,
                     std::span<std::uint8_t> outIcmpPacket) noexcept;

    [[nodiscard]] static foundation::Expected<PingDiagResult>
    EvaluatePingReply(std::span<const std::uint8_t> icmpReply, std::uint16_t expectedIdent,
                      std::uint64_t receivedAtMs) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildHttpGetProbe(std::string_view host, std::string_view targetPath,
                      std::span<std::uint8_t> outRequest) noexcept;

    [[nodiscard]] static foundation::Expected<HttpProbeResult>
    EvaluateHttpProbeReply(std::span<const std::uint8_t> httpReply) noexcept;
};

} // namespace gbx::environment::companion_sync_service
