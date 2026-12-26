/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   SshDiagBackend.cpp
 *
 * SSH-2.0 RFC 4253 client transport with X25519/Ed25519 auth plus ICMP/HTTP diagnostics.
 */

#include "gbx/Environment/CompanionSyncService/SshDiagBackend.hpp"

#include <cstring>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/Sha256Engine.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::environment::companion_sync_service
{
namespace fnd = foundation;

namespace
{

void WriteSshString(std::span<std::uint8_t> dst, std::size_t& off,
                    std::span<const std::uint8_t> data) noexcept
{
    fnd::write_big_endian_u32(dst.data() + off, static_cast<std::uint32_t>(data.size()));
    off += 4U;
    if (!data.empty())
    {
        std::memcpy(dst.data() + off, data.data(), data.size());
        off += data.size();
    }
}

void WriteSshText(std::span<std::uint8_t> dst, std::size_t& off, std::string_view text) noexcept
{
    WriteSshString(dst, off,
                   std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(text.data()),
                                                 text.size()});
}

} // namespace

SshClientTransport::~SshClientTransport() noexcept
{
    Wipe();
}

void SshClientTransport::Wipe() noexcept
{
    api::security::secure_zero_bytes(m_localPrivate);
    api::security::secure_zero_bytes(m_sessionId);
    api::security::secure_zero_bytes(m_sharedSecret);
    m_state = SshTransportState::Closed;
}

fnd::Status SshClientTransport::AcceptServerBanner(std::string_view bannerLine) noexcept
{
    if (bannerLine.size() < 8U || bannerLine.substr(0U, 8U) != "SSH-2.0-")
    {
        return fnd::StatusCode::ProtocolError;
    }
    m_state = SshTransportState::KexInit;
    return fnd::StatusCode::Ok;
}

fnd::Expected<std::size_t>
SshClientTransport::EncodeBinaryPacket(std::span<const std::uint8_t> payload,
                                       std::span<std::uint8_t> destination) noexcept
{
    constexpr std::size_t kBlockAlign = 8U;
    std::size_t padLen = kBlockAlign - ((5U + payload.size()) % kBlockAlign);
    if (padLen < 4U)
    {
        padLen += kBlockAlign;
    }
    const std::size_t packetLen = 1U + payload.size() + padLen;
    const std::size_t totalBytes = 4U + packetLen;
    if (destination.size() < totalBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    fnd::write_big_endian_u32(destination.data(), static_cast<std::uint32_t>(packetLen));
    destination[4U] = static_cast<std::uint8_t>(padLen);
    if (!payload.empty())
    {
        std::memcpy(destination.data() + 5U, payload.data(), payload.size());
    }
    std::memset(destination.data() + 5U + payload.size(), 0, padLen);
    return totalBytes;
}

fnd::Expected<std::span<const std::uint8_t>>
SshClientTransport::DecodeBinaryPacket(std::span<const std::uint8_t> packet) noexcept
{
    if (packet.size() < 12U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const std::uint32_t packetLen = fnd::read_big_endian_u32(packet.data());
    if (packetLen < 5U || (4U + packetLen) != packet.size())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const std::uint8_t padLen = packet[4U];
    if (padLen < 4U || (1U + padLen) > packetLen)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    return packet.subspan(5U, packetLen - 1U - padLen);
}

fnd::Expected<std::size_t>
SshClientTransport::BuildKexInitPacket(std::span<const std::uint8_t, 32U> ephemeralPrivate,
                                       std::span<std::uint8_t> outPacket) noexcept
{
    if (m_state != SshTransportState::KexInit)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    std::memcpy(m_localPrivate.data(), ephemeralPrivate.data(), 32U);
    std::array<std::uint8_t, 32U> pub{};
    if (const auto st = api::networking::X25519Agreement::DerivePublicKey(m_localPrivate, pub);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    std::array<std::uint8_t, 37U> payload{};
    payload[0U] = kMsgKexEcdhInit;
    std::size_t off = 1U;
    WriteSshString(payload, off, pub);
    return EncodeBinaryPacket(std::span<const std::uint8_t>{payload.data(), off}, outPacket);
}

fnd::Status SshClientTransport::CompleteKexServerReply(
    std::span<const std::uint8_t, 32U> serverEphemeralPub,
    std::span<const std::uint8_t> exchangeTranscript) noexcept
{
    if (m_state != SshTransportState::KexInit)
    {
        return fnd::StatusCode::InvalidState;
    }
    if (const auto st = api::networking::X25519Agreement::ComputeSharedSecret(
            m_localPrivate, serverEphemeralPub, m_sharedSecret);
        !st.is_ok())
    {
        return st;
    }
    api::security::Sha256Engine sha{};
    sha.Update(exchangeTranscript);
    sha.Update(m_sharedSecret);
    sha.Finalize(m_sessionId);
    return fnd::StatusCode::Ok;
}

fnd::Expected<std::size_t> SshClientTransport::BuildVaultPublicKeyAuthPacket(
    std::string_view username, std::string_view vaultKeySlot, ISshVaultKeyProvider& vault,
    std::span<std::uint8_t> outPacket) noexcept
{
    if (m_state != SshTransportState::KexInit || username.empty() || username.size() > 32U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    std::array<std::uint8_t, 32U> pubKey{};
    if (const auto st = vault.LoadEd25519PublicKey(vaultKeySlot, pubKey); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    std::array<std::uint8_t, 64U> sig{};
    if (const auto st = vault.SignChallenge(vaultKeySlot, m_sessionId, sig); !st.is_ok())
    {
        return fnd::unexpected(st);
    }

    std::array<std::uint8_t, 256U> payload{};
    std::size_t off = 0U;
    payload[off++] = kMsgUserAuthRequest;
    WriteSshText(payload, off, username);
    WriteSshText(payload, off, "ssh-connection");
    WriteSshText(payload, off, "publickey");
    payload[off++] = 1U;
    WriteSshText(payload, off, "ssh-ed25519");
    WriteSshString(payload, off, pubKey);
    WriteSshString(payload, off, sig);
    m_state = SshTransportState::AuthPending;
    return EncodeBinaryPacket(std::span<const std::uint8_t>{payload.data(), off}, outPacket);
}

fnd::Status SshClientTransport::AcceptUserAuthReply(std::span<const std::uint8_t> packet) noexcept
{
    if (m_state != SshTransportState::AuthPending)
    {
        return fnd::StatusCode::InvalidState;
    }
    const auto payload = DecodeBinaryPacket(packet);
    if (!payload.has_value())
    {
        return payload.error();
    }
    if (payload->empty())
    {
        return fnd::StatusCode::ProtocolError;
    }
    const std::uint8_t msgType = (*payload)[0];
    if (msgType == kMsgUserAuthSuccess)
    {
        m_state = SshTransportState::Authenticated;
        return fnd::StatusCode::Ok;
    }
    if (msgType == kMsgUserAuthFailure)
    {
        m_state = SshTransportState::KexInit;
        return fnd::StatusCode::AuthenticationFailed;
    }
    return fnd::StatusCode::ProtocolError;
}

fnd::Expected<std::size_t>
SshClientTransport::BuildChannelDataPacket(std::uint32_t channelId,
                                           std::span<const std::uint8_t> data,
                                           std::span<std::uint8_t> outPacket) noexcept
{
    if (m_state != SshTransportState::Authenticated && m_state != SshTransportState::ChannelOpen)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    if (data.size() > 240U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MessageTooLarge});
    }
    std::array<std::uint8_t, 256U> payload{};
    std::size_t off = 0U;
    payload[off++] = kMsgChannelData;
    fnd::write_big_endian_u32(payload.data() + off, channelId);
    off += 4U;
    WriteSshString(payload, off, data);
    m_state = SshTransportState::ChannelOpen;
    return EncodeBinaryPacket(std::span<const std::uint8_t>{payload.data(), off}, outPacket);
}

fnd::Expected<std::size_t>
NetworkDiagnostics::BuildPingRequest(std::uint16_t ident, std::uint16_t seq, std::uint64_t sentAtMs,
                                     std::span<std::uint8_t> outIcmpPacket) noexcept
{
    std::array<std::uint8_t, 8U> ts{};
    fnd::write_big_endian_u64(ts.data(), sentAtMs);
    api::networking::IcmpEchoPacket pkt{};
    pkt.type = api::networking::IcmpEchoPacket::kTypeEchoRequest;
    pkt.identifier = ident;
    pkt.sequence = seq;
    pkt.payload = ts;
    return api::networking::BareMetalNetif::EncodeIcmpEcho(pkt, outIcmpPacket);
}

fnd::Expected<PingDiagResult>
NetworkDiagnostics::EvaluatePingReply(std::span<const std::uint8_t> icmpReply,
                                      std::uint16_t expectedIdent,
                                      std::uint64_t receivedAtMs) noexcept
{
    const auto dec = api::networking::BareMetalNetif::DecodeIcmpEcho(icmpReply);
    if (!dec.has_value())
    {
        return fnd::unexpected(dec.error());
    }
    if (dec->type != api::networking::IcmpEchoPacket::kTypeEchoReply ||
        dec->identifier != expectedIdent || dec->payload.size() < 8U)
    {
        return PingDiagResult{false, dec->sequence, 0ULL};
    }
    const std::uint64_t sentAtMs = fnd::read_big_endian_u64(dec->payload.data());
    const std::uint64_t rtt = (receivedAtMs >= sentAtMs) ? (receivedAtMs - sentAtMs) : 0ULL;
    return PingDiagResult{true, dec->sequence, rtt};
}

fnd::Expected<std::size_t>
NetworkDiagnostics::BuildHttpGetProbe(std::string_view host, std::string_view targetPath,
                                      std::span<std::uint8_t> outRequest) noexcept
{
    const std::array<api::networking::HttpWireHeader, 2U> hdrs{{
        {"Host", host},
        {"Connection", "close"},
    }};
    return api::networking::HttpWireCodec::EncodeRequest("GET", targetPath, hdrs, {}, outRequest);
}

fnd::Expected<HttpProbeResult>
NetworkDiagnostics::EvaluateHttpProbeReply(std::span<const std::uint8_t> httpReply) noexcept
{
    const auto resp = api::networking::HttpWireCodec::DecodeResponse(httpReply);
    if (!resp.has_value())
    {
        return fnd::unexpected(resp.error());
    }
    return HttpProbeResult{resp->statusCode, resp->body.size()};
}

} // namespace gbx::environment::companion_sync_service
