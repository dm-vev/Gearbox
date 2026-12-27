/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   Tls13Handshake.cpp
 *
 * RFC 8446 TLS 1.3 client handshake state machine implementation (zero heap).
 */

#include "gbx/Api/Networking/Tls13Handshake.hpp"

#include <cstring>

#include "gbx/Api/Security/EcdsaP256.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"

namespace gbx::api::networking
{
namespace fnd = foundation;
using namespace tls13_wire;

namespace
{
constexpr std::uint8_t kFlagEe = 0x01U, kFlagCert = 0x02U, kFlagCv = 0x04U, kFlagFin = 0x08U;
} // namespace

Tls13Handshake::~Tls13Handshake() noexcept
{
    Wipe();
}

fnd::Expected<std::size_t> Tls13Handshake::BuildClientHello(
    std::string_view serverName, std::span<const std::uint8_t, kRandomBytes> clientRandom,
    std::span<const std::uint8_t, X25519Agreement::kKeyBytes> ephemeralPrivate,
    std::span<std::uint8_t> outRecord) noexcept
{
    Wipe();
    if (serverName.size() > 128U)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    std::memcpy(m_localPrivate.data(), ephemeralPrivate.data(), 32U);
    std::array<std::uint8_t, 32U> pub{};
    if (const auto st = X25519Agreement::DerivePublicKey(m_localPrivate, pub); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const bool sendSni = !serverName.empty() && !IsIpLiteral(serverName);
    const std::size_t sniLen = sendSni ? (9U + serverName.size()) : 0U;
    const std::size_t extsLen = sniLen + 67U;
    const std::size_t bodyLen = 43U + extsLen, recLen = 4U + bodyLen;
    if (outRecord.size() < 5U + recLen)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    std::uint8_t* p = outRecord.data();
    p[0U] = kRecordHandshake;
    fnd::write_big_endian_u16(p + 1U, kTlsRecordVersionClientHello);
    fnd::write_big_endian_u16(p + 3U, static_cast<std::uint16_t>(recLen));
    p[5U] = kMsgClientHello;
    WriteU24(p + 6U, bodyLen);
    fnd::write_big_endian_u16(p + 9U, kTlsLegacyVersion);
    std::memcpy(p + 11U, clientRandom.data(), 32U);
    std::size_t o = 43U;
    p[o++] = 0U;
    fnd::write_big_endian_u16(p + o, 2U);
    fnd::write_big_endian_u16(p + o + 2U, kCipherAes128GcmSha256);
    p[o + 4U] = 1U;
    p[o + 5U] = 0U;
    fnd::write_big_endian_u16(p + o + 6U, static_cast<std::uint16_t>(extsLen));
    o += 8U;
    if (sendSni)
    {
        WriteExtHdr(p + o, kExtServerName, static_cast<std::uint16_t>(5U + serverName.size()));
        fnd::write_big_endian_u16(p + o + 4U, static_cast<std::uint16_t>(3U + serverName.size()));
        p[o + 6U] = 0U;
        fnd::write_big_endian_u16(p + o + 7U, static_cast<std::uint16_t>(serverName.size()));
        std::memcpy(p + o + 9U, serverName.data(), serverName.size());
        o += sniLen;
    }
    const std::array<std::uint8_t, 35U> tail = {
        0x00, 0x2B, 0x00, 0x03, 0x02, 0x03, 0x04, 0x00, 0x0A, 0x00, 0x04, 0x00,
        0x02, 0x00, 0x1D, 0x00, 0x0D, 0x00, 0x06, 0x00, 0x04, 0x04, 0x03, 0x08,
        0x04, 0x00, 0x33, 0x00, 0x26, 0x00, 0x24, 0x00, 0x1D, 0x00, 0x20};
    std::memcpy(p + o, tail.data(), tail.size());
    std::memcpy(p + o + tail.size(), pub.data(), 32U);
    m_transcript.Reset();
    m_transcript.Update(outRecord.subspan(5U, recLen));
    m_state = Tls13HandshakeState::ClientHelloSent;
    return 5U + recLen;
}

fnd::Status Tls13Handshake::HandleServerHandshakeMsg(std::span<const std::uint8_t> msg,
                                                     const TlsPinValidator& pinValidator,
                                                     std::uint64_t currentEpochSec,
                                                     bool clockSynced, bool airplaneMode) noexcept
{
    const std::uint8_t type = msg[0U];
    const auto body = msg.subspan(4U);
    if (type == kMsgEncryptedExtensions && m_flightFlags == 0U)
    {
        m_flightFlags |= kFlagEe;
        m_transcript.Update(msg);
        return fnd::StatusCode::Ok;
    }
    if (type == kMsgCertificate && m_flightFlags == kFlagEe)
    {
        auto st = ExtractLeafCertInfo(body, m_peerCert);
        if (st.is_ok())
        {
            st = pinValidator.Enforce({m_peerCert.spkiSha256, m_peerCert.notBeforeEpochSec,
                                       m_peerCert.notAfterEpochSec, currentEpochSec, clockSynced,
                                       airplaneMode});
        }
        if (st.is_ok())
        {
            m_flightFlags |= kFlagCert;
            m_transcript.Update(msg);
        }
        return st;
    }
    if (type == kMsgCertificateVerify && m_flightFlags == (kFlagEe | kFlagCert))
    {
        if (body.size() < 5U || fnd::read_big_endian_u16(body.data()) != kSigEcdsaSecp256r1Sha256 ||
            fnd::read_big_endian_u16(body.data() + 2U) + 4U != body.size())
        {
            return fnd::StatusCode::ProtocolError;
        }
        if (!m_peerCert.hasEcP256PubKey)
        {
            return fnd::StatusCode::AuthenticationFailed;
        }
        std::array<std::uint8_t, 130U> cvIn{};
        cvIn.fill(0x20U);
        constexpr std::string_view kCtx{"TLS 1.3, server CertificateVerify"};
        std::memcpy(cvIn.data() + 64U, kCtx.data(), kCtx.size());
        cvIn[97U] = 0x00U;
        const auto th = m_transcript.DigestCurrent();
        std::memcpy(cvIn.data() + 98U, th.data(), 32U);
        if (!security::VerifyEcdsaP256Sha256(
                m_peerCert.ecP256PubKey, security::Sha256Engine::Compute(cvIn), body.subspan(4U)))
        {
            return fnd::StatusCode::AuthenticationFailed;
        }
        m_flightFlags |= kFlagCv;
        m_transcript.Update(msg);
        return fnd::StatusCode::Ok;
    }
    if (type == kMsgFinished && m_flightFlags == (kFlagEe | kFlagCert | kFlagCv) &&
        body.size() == kSecretBytes)
    {
        std::array<std::uint8_t, kSecretBytes> expected{};
        auto st = Tls13KeySchedule::ComputeFinishedVerifyData(
            m_serverHsSecret, m_transcript.DigestCurrent(), expected);
        if (!st.is_ok() || !TlsPinValidator::ConstantTimeEquals(expected, body))
        {
            return st.is_ok() ? fnd::StatusCode::AuthenticationFailed : st;
        }
        m_transcript.Update(msg);
        st = Tls13KeySchedule::DeriveAppSecrets(m_masterSecret, m_transcript.DigestCurrent(),
                                                m_clientAppSecret, m_serverAppSecret);
        if (st.is_ok())
        {
            m_flightFlags |= kFlagFin;
            m_state = Tls13HandshakeState::ServerFinishedVerified;
        }
        return st;
    }
    return fnd::StatusCode::ProtocolError;
}

fnd::Status Tls13Handshake::FeedServerHandshakeBytes(std::span<const std::uint8_t> bytes,
                                                     const TlsPinValidator& pinValidator,
                                                     std::uint64_t currentEpochSec,
                                                     bool clockSynced, bool airplaneMode,
                                                     std::span<std::uint8_t> reasm,
                                                     std::size_t& reasmLen) noexcept
{
    for (std::size_t off = 0U; off < bytes.size() && (m_flightFlags & kFlagFin) == 0U;)
    {
        const std::size_t avail = bytes.size() - off;
        if (reasmLen == 0U && avail >= 4U && ReadU24(bytes.data() + off + 1U) + 4U <= avail)
        {
            const std::size_t fullLen = ReadU24(bytes.data() + off + 1U) + 4U;
            const auto st = HandleServerHandshakeMsg(bytes.subspan(off, fullLen), pinValidator,
                                                     currentEpochSec, clockSynced, airplaneMode);
            off += fullLen;
            if (!st.is_ok())
            {
                return st;
            }
            continue;
        }
        const std::size_t need =
            (reasmLen >= 4U) ? (ReadU24(reasm.data() + 1U) + 4U - reasmLen) : (4U - reasmLen);
        const std::size_t take = (avail < need) ? avail : need;
        if (take > reasm.size() - reasmLen)
        {
            return fnd::StatusCode::BufferTooSmall;
        }
        std::memcpy(reasm.data() + reasmLen, bytes.data() + off, take);
        reasmLen += take;
        off += take;
        if (reasmLen >= 4U)
        {
            const std::size_t fullLen = ReadU24(reasm.data() + 1U) + 4U;
            if (fullLen > reasm.size())
            {
                return fnd::StatusCode::BufferTooSmall;
            }
            if (reasmLen == fullLen)
            {
                const auto st =
                    HandleServerHandshakeMsg(reasm.subspan(0U, fullLen), pinValidator,
                                             currentEpochSec, clockSynced, airplaneMode);
                reasmLen = 0U;
                if (!st.is_ok())
                {
                    return st;
                }
            }
        }
    }
    return fnd::StatusCode::Ok;
}

fnd::Status Tls13Handshake::ProcessServerRecord(std::span<const std::uint8_t> rec,
                                                const TlsPinValidator& pinValidator,
                                                std::uint64_t currentEpochSec, bool clockSynced,
                                                bool airplaneMode,
                                                std::span<std::uint8_t> plaintextScratch,
                                                std::span<std::uint8_t> hsReasmBuf,
                                                std::size_t& hsReasmLen) noexcept
{
    if (m_state != Tls13HandshakeState::ServerHelloProcessed || rec.size() < 5U)
    {
        return (m_state != Tls13HandshakeState::ServerHelloProcessed)
                   ? fnd::StatusCode::InvalidState
                   : fnd::StatusCode::MalformedPayload;
    }
    const std::size_t recLen = fnd::read_big_endian_u16(rec.data() + 3U);
    if (recLen + 5U != rec.size())
    {
        return fnd::StatusCode::MalformedPayload;
    }
    if (rec[0U] == kRecordChangeCipherSpec)
    {
        return (recLen == 1U && rec[5U] == 0x01U) ? fnd::StatusCode::Ok
                                                  : fnd::StatusCode::ProtocolError;
    }
    if (rec[0U] == kRecordAlert)
    {
        m_state = Tls13HandshakeState::Failed;
        return fnd::StatusCode::AuthenticationFailed;
    }
    TlsContentType ct = TlsContentType::Invalid;
    const auto ptLen = m_hsSession.OpenRecord(rec, ct, plaintextScratch);
    if (!ptLen.has_value() || ct != TlsContentType::Handshake)
    {
        m_state = Tls13HandshakeState::Failed;
        return ptLen.has_value() ? fnd::StatusCode::ProtocolError : ptLen.error();
    }
    const auto st = FeedServerHandshakeBytes(plaintextScratch.subspan(0U, *ptLen), pinValidator,
                                             currentEpochSec, clockSynced, airplaneMode, hsReasmBuf,
                                             hsReasmLen);
    if (!st.is_ok())
    {
        m_state = Tls13HandshakeState::Failed;
    }
    return st;
}

fnd::Expected<std::size_t>
Tls13Handshake::BuildClientFinished(std::span<std::uint8_t> outClientFinishedRecord,
                                    TlsRecordSession& outAppSession) noexcept
{
    if (m_state != Tls13HandshakeState::ServerFinishedVerified)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidState});
    }
    std::array<std::uint8_t, 36U> cf{kMsgFinished, 0U, 0U, 32U};
    if (const auto st = Tls13KeySchedule::ComputeFinishedVerifyData(
            m_clientHsSecret, m_transcript.DigestCurrent(),
            std::span<std::uint8_t, 32U>{cf.data() + 4U, 32U});
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    const auto recLen =
        m_hsSession.SealRecord(TlsContentType::Handshake, cf, outClientFinishedRecord);
    if (!recLen.has_value())
    {
        return fnd::unexpected(recLen.error());
    }
    if (const auto st = outAppSession.Initialize(m_clientAppSecret, m_serverAppSecret, true);
        !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    m_hsSession.Wipe();
    security::secure_zero_bytes(m_localPrivate);
    security::secure_zero_bytes(m_clientHsSecret);
    security::secure_zero_bytes(m_serverHsSecret);
    security::secure_zero_bytes(m_masterSecret);
    security::secure_zero_bytes(m_clientAppSecret);
    security::secure_zero_bytes(m_serverAppSecret);
    m_state = Tls13HandshakeState::Established;
    return *recLen;
}

fnd::Expected<std::size_t> Tls13Handshake::ProcessServerFlight(
    std::span<const std::uint8_t> flight, const TlsPinValidator& pinValidator,
    std::uint64_t currentEpochSec, bool clockSynced, bool airplaneMode,
    std::span<std::uint8_t> plaintextScratch, std::span<std::uint8_t> hsReasmBuf,
    std::span<std::uint8_t> outClientFinishedRecord, TlsRecordSession& outAppSession) noexcept
{
    std::size_t off = 0U, reasmLen = 0U;
    while (off < flight.size() && m_state != Tls13HandshakeState::ServerFinishedVerified)
    {
        if (flight.size() - off < 5U)
        {
            m_state = Tls13HandshakeState::Failed;
            return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
        }
        const std::size_t len = fnd::read_big_endian_u16(flight.data() + off + 3U) + 5U;
        if (len > flight.size() - off)
        {
            m_state = Tls13HandshakeState::Failed;
            return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
        }
        const auto rec = flight.subspan(off, len);
        off += len;
        const auto st =
            (m_state == Tls13HandshakeState::ClientHelloSent)
                ? ProcessServerHello(rec)
                : ProcessServerRecord(rec, pinValidator, currentEpochSec, clockSynced, airplaneMode,
                                      plaintextScratch, hsReasmBuf, reasmLen);
        if (!st.is_ok())
        {
            return fnd::unexpected(st);
        }
    }
    return BuildClientFinished(outClientFinishedRecord, outAppSession);
}

} // namespace gbx::api::networking
