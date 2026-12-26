/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   Tls13Handshake.cpp
 *
 * RFC 8446 TLS 1.3 client handshake FSM with X25519 key exchange and SPKI pinning.
 */

#include "gbx/Api/Networking/Tls13Handshake.hpp"

#include <cstring>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::networking
{
namespace fnd = foundation;

namespace
{

[[nodiscard]] fnd::Status WriteHsHdr(std::uint8_t msgType, std::size_t bodyLen,
                                     std::span<std::uint8_t> dst) noexcept
{
    if (dst.size() < 4U + bodyLen || bodyLen > 0x00FFFFFFU)
    {
        return fnd::StatusCode::BufferTooSmall;
    }
    dst[0U] = msgType;
    dst[1U] = static_cast<std::uint8_t>((bodyLen >> 16U) & 0xFFU);
    dst[2U] = static_cast<std::uint8_t>((bodyLen >> 8U) & 0xFFU);
    dst[3U] = static_cast<std::uint8_t>(bodyLen & 0xFFU);
    return fnd::StatusCode::Ok;
}

[[nodiscard]] fnd::Status ParseHelloPeerKey(std::span<const std::uint8_t> msg,
                                            std::uint8_t expectedType,
                                            std::span<std::uint8_t, 32U> outPeerKey) noexcept
{
    if (msg.size() < 74U || msg[0U] != expectedType)
    {
        return fnd::StatusCode::MalformedPayload;
    }
    const std::size_t bodyLen = (static_cast<std::size_t>(msg[1U]) << 16U) |
                                (static_cast<std::size_t>(msg[2U]) << 8U) | msg[3U];
    if (bodyLen + 4U != msg.size())
    {
        return fnd::StatusCode::MalformedPayload;
    }
    if (fnd::read_big_endian_u16(msg.data() + 4U) != Tls13Handshake::kTlsVersion13 ||
        fnd::read_big_endian_u16(msg.data() + 38U) != Tls13Handshake::kCipherAes256GcmSha256 ||
        fnd::read_big_endian_u16(msg.data() + 40U) != Tls13Handshake::kGroupX25519)
    {
        return fnd::StatusCode::ProtocolError;
    }
    std::memcpy(outPeerKey.data(), msg.data() + 42U, 32U);
    return fnd::StatusCode::Ok;
}

[[nodiscard]] fnd::Status WriteHelloCore(std::uint8_t msgType, std::size_t bodyLen,
                                         std::span<const std::uint8_t, 32U> rnd,
                                         std::span<const std::uint8_t, 32U> pubKey,
                                         std::span<std::uint8_t> dst) noexcept
{
    if (const auto st = WriteHsHdr(msgType, bodyLen, dst); !st.is_ok())
    {
        return st;
    }
    fnd::write_big_endian_u16(dst.data() + 4U, Tls13Handshake::kTlsVersion13);
    std::memcpy(dst.data() + 6U, rnd.data(), 32U);
    fnd::write_big_endian_u16(dst.data() + 38U, Tls13Handshake::kCipherAes256GcmSha256);
    fnd::write_big_endian_u16(dst.data() + 40U, Tls13Handshake::kGroupX25519);
    std::memcpy(dst.data() + 42U, pubKey.data(), 32U);
    return fnd::StatusCode::Ok;
}

[[nodiscard]] security::Sha256Engine::Sha256Digest
HashParts(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b,
          std::span<const std::uint8_t> c = {}) noexcept
{
    security::Sha256Engine sha{};
    sha.Update(a);
    sha.Update(b);
    if (!c.empty())
    {
        sha.Update(c);
    }
    return sha.Finalize();
}

} // namespace

fnd::Expected<std::size_t> Tls13Handshake::BuildClientHello(
    std::string_view serverName, std::span<const std::uint8_t, kRandomBytes> clientRandom,
    std::span<const std::uint8_t, X25519Agreement::kKeyBytes> ephemeralPrivate,
    std::span<std::uint8_t> outHandshakeMsg) noexcept
{
    Wipe();
    if (serverName.size() > 128U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    std::memcpy(m_localPrivate.data(), ephemeralPrivate.data(), 32U);
    std::array<std::uint8_t, 32U> pubKey{};
    if (const auto st = X25519Agreement::DerivePublicKey(m_localPrivate, pubKey); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const std::size_t bodyLen = 72U + serverName.size();
    if (const auto st =
            WriteHelloCore(kMsgClientHello, bodyLen, clientRandom, pubKey, outHandshakeMsg);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    fnd::write_big_endian_u16(outHandshakeMsg.data() + 74U,
                              static_cast<std::uint16_t>(serverName.size()));
    if (!serverName.empty())
    {
        std::memcpy(outHandshakeMsg.data() + 76U, serverName.data(), serverName.size());
    }
    const std::size_t total = 4U + bodyLen;
    if (total > m_clientHelloBuf.size())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    std::memcpy(m_clientHelloBuf.data(), outHandshakeMsg.data(), total);
    m_clientHelloLen = total;
    m_transcript.Reset();
    m_transcript.Update(outHandshakeMsg.subspan(0U, total));
    m_state = Tls13HandshakeState::ClientHelloSent;
    return total;
}

fnd::Expected<std::size_t> Tls13Handshake::ServerProcessClientHello(
    std::span<const std::uint8_t> clientHelloMsg,
    std::span<const std::uint8_t, kRandomBytes> serverRandom,
    std::span<const std::uint8_t, X25519Agreement::kKeyBytes> serverPrivate,
    std::span<std::uint8_t> outServerHelloMsg, std::span<std::uint8_t> outServerFinishedMsg,
    TlsRecordSession& outRecordSession) noexcept
{
    Wipe();
    std::array<std::uint8_t, 32U> clientPub{}, serverPub{}, shared{};
    security::ScopedMemoryZeroizer sharedGuard{shared};
    if (const auto st = ParseHelloPeerKey(clientHelloMsg, kMsgClientHello, clientPub); !st.is_ok())
    {
        m_state = Tls13HandshakeState::Failed;
        return fnd::unexpected(st);
    }
    if (const auto st = X25519Agreement::DerivePublicKey(serverPrivate, serverPub); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (const auto st = X25519Agreement::ComputeSharedSecret(serverPrivate, clientPub, shared);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (const auto st =
            WriteHelloCore(kMsgServerHello, 70U, serverRandom, serverPub, outServerHelloMsg);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const auto shSpan = outServerHelloMsg.subspan(0U, 74U);
    const auto helloHash = HashParts(clientHelloMsg, shSpan);
    if (const auto st = DeriveKeySchedule(shared, helloHash); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (const auto st = WriteHsHdr(kMsgFinished, kSecretBytes, outServerFinishedMsg); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const std::span<std::uint8_t, kSecretBytes> sfBody{outServerFinishedMsg.data() + 4U,
                                                       kSecretBytes};
    if (const auto st = ComputeFinishedVerifyData(m_serverHsSecret, helloHash, sfBody); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const auto sfSpan = outServerFinishedMsg.subspan(0U, 36U);
    m_transcript.Reset();
    m_transcript.Update(clientHelloMsg);
    m_transcript.Update(shSpan);
    m_transcript.Update(sfSpan);
    const auto sfHash = HashParts(clientHelloMsg, shSpan, sfSpan);
    if (const auto st = DeriveSecret(m_masterSecret, "c ap traffic", sfHash, m_clientAppSecret);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (const auto st = DeriveSecret(m_masterSecret, "s ap traffic", sfHash, m_serverAppSecret);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (const auto st = outRecordSession.Initialize(m_clientAppSecret, m_serverAppSecret, false);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    m_state = Tls13HandshakeState::ServerHelloProcessed;
    return std::size_t{74U};
}

fnd::Expected<std::size_t> Tls13Handshake::ClientProcessServerFlight(
    std::span<const std::uint8_t> serverHelloMsg, std::span<const std::uint8_t> serverFinishedMsg,
    const TlsPinValidator& pinValidator, const Tls13PeerCertInfo& peerCert,
    std::uint64_t currentEpochSec, bool clockSynced, bool airplaneMode,
    std::span<std::uint8_t> outClientFinishedMsg, TlsRecordSession& outRecordSession) noexcept
{
    if (m_state != Tls13HandshakeState::ClientHelloSent)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    const TlsPeerCheckInput pinIn{peerCert.spkiSha256,
                                  peerCert.notBeforeEpochSec,
                                  peerCert.notAfterEpochSec,
                                  currentEpochSec,
                                  clockSynced,
                                  airplaneMode};
    if (const auto pinSt = pinValidator.Enforce(pinIn); !pinSt.is_ok())
    {
        m_state = Tls13HandshakeState::Failed;
        return fnd::unexpected(pinSt);
    }
    std::array<std::uint8_t, 32U> serverPub{}, shared{}, expectedSf{};
    security::ScopedMemoryZeroizer sharedGuard{shared};
    if (const auto st = ParseHelloPeerKey(serverHelloMsg, kMsgServerHello, serverPub); !st.is_ok())
    {
        m_state = Tls13HandshakeState::Failed;
        return fnd::unexpected(st);
    }
    if (serverFinishedMsg.size() != 36U || serverFinishedMsg[0U] != kMsgFinished)
    {
        m_state = Tls13HandshakeState::Failed;
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    if (const auto st = X25519Agreement::ComputeSharedSecret(m_localPrivate, serverPub, shared);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const std::span<const std::uint8_t> chSpan{m_clientHelloBuf.data(), m_clientHelloLen};
    const auto helloHash = HashParts(chSpan, serverHelloMsg);
    if (const auto st = DeriveKeySchedule(shared, helloHash); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (const auto st = ComputeFinishedVerifyData(m_serverHsSecret, helloHash, expectedSf);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (!TlsPinValidator::ConstantTimeEquals(expectedSf,
                                             serverFinishedMsg.subspan(4U, kSecretBytes)))
    {
        m_state = Tls13HandshakeState::Failed;
        return fnd::unexpected(fnd::Status{fnd::StatusCode::AuthenticationFailed});
    }
    const auto sfHash = HashParts(chSpan, serverHelloMsg, serverFinishedMsg);
    if (const auto st = DeriveSecret(m_masterSecret, "c ap traffic", sfHash, m_clientAppSecret);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (const auto st = DeriveSecret(m_masterSecret, "s ap traffic", sfHash, m_serverAppSecret);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (const auto st = WriteHsHdr(kMsgFinished, kSecretBytes, outClientFinishedMsg); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const std::span<std::uint8_t, kSecretBytes> cfBody{outClientFinishedMsg.data() + 4U,
                                                       kSecretBytes};
    if (const auto st = ComputeFinishedVerifyData(m_clientHsSecret, sfHash, cfBody); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (const auto st = outRecordSession.Initialize(m_clientAppSecret, m_serverAppSecret, true);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    m_state = Tls13HandshakeState::Established;
    return std::size_t{36U};
}

fnd::Status
Tls13Handshake::ServerVerifyClientFinished(std::span<const std::uint8_t> clientFinishedMsg) noexcept
{
    if (m_state != Tls13HandshakeState::ServerHelloProcessed)
    {
        return fnd::StatusCode::InvalidState;
    }
    if (clientFinishedMsg.size() != 36U || clientFinishedMsg[0U] != kMsgFinished)
    {
        return fnd::StatusCode::MalformedPayload;
    }
    const auto fullHash = m_transcript.Finalize();
    std::array<std::uint8_t, kSecretBytes> expected{};
    if (const auto st = ComputeFinishedVerifyData(m_clientHsSecret, fullHash, expected);
        !st.is_ok())
    {
        return st;
    }
    if (!TlsPinValidator::ConstantTimeEquals(expected, clientFinishedMsg.subspan(4U, kSecretBytes)))
    {
        m_state = Tls13HandshakeState::Failed;
        return fnd::StatusCode::AuthenticationFailed;
    }
    m_state = Tls13HandshakeState::Established;
    return fnd::StatusCode::Ok;
}

} // namespace gbx::api::networking
