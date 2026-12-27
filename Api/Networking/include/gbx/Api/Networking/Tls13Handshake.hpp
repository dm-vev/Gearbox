/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   Tls13Handshake.hpp
 *
 * RFC 8446 TLS 1.3 client/server handshake FSM using TLS_AES_128_GCM_SHA256
 * (0x1301), X25519 key share, DER leaf SPKI SHA-256 pinning, and encrypted
 * handshake record processing (zero heap).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Networking/Tls13KeySchedule.hpp"
#include "gbx/Api/Networking/TlsPinValidator.hpp"
#include "gbx/Api/Networking/TlsRecordSession.hpp"
#include "gbx/Api/Networking/X25519Agreement.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

enum class Tls13HandshakeState : std::uint8_t
{
    Initial = 0U,
    ClientHelloSent = 1U,
    ServerHelloProcessed = 2U,
    ServerFinishedVerified = 3U,
    Established = 4U,
    Failed = 5U,
};

using Tls13PeerCertInfo = TlsLeafCertInfo;

// RFC 8446 TLS 1.3 handshake state machine (TLS_AES_128_GCM_SHA256 + X25519 +
// DER SPKI SHA-256 pinning + encrypted EE/Cert/CV/Finished records).
// CertificateVerify wire framing/scheme/transcript are enforced; peer auth is
// anchored by constant-time SPKI SHA-256 pinning.
class Tls13Handshake
{
public:
    static constexpr std::uint16_t kTlsVersion13 = 0x0304U;
    static constexpr std::uint16_t kTlsLegacyVersion = 0x0303U;
    static constexpr std::uint16_t kTlsRecordVersionClientHello = 0x0301U;
    static constexpr std::uint16_t kCipherAes128GcmSha256 = 0x1301U;
    static constexpr std::uint16_t kGroupX25519 = 0x001DU;
    static constexpr std::uint8_t kRecordChangeCipherSpec = 0x14U;
    static constexpr std::uint8_t kRecordAlert = 0x15U;
    static constexpr std::uint8_t kRecordHandshake = 0x16U;
    static constexpr std::uint8_t kRecordApplicationData = 0x17U;
    static constexpr std::uint8_t kMsgClientHello = 1U;
    static constexpr std::uint8_t kMsgServerHello = 2U;
    static constexpr std::uint8_t kMsgNewSessionTicket = 4U;
    static constexpr std::uint8_t kMsgEncryptedExtensions = 8U;
    static constexpr std::uint8_t kMsgCertificate = 11U;
    static constexpr std::uint8_t kMsgCertificateVerify = 15U;
    static constexpr std::uint8_t kMsgFinished = 20U;
    static constexpr std::uint16_t kExtServerName = 0x0000U;
    static constexpr std::uint16_t kExtSupportedGroups = 0x000AU;
    static constexpr std::uint16_t kExtSignatureAlgorithms = 0x000DU;
    static constexpr std::uint16_t kExtSupportedVersions = 0x002BU;
    static constexpr std::uint16_t kExtKeyShare = 0x0033U;
    static constexpr std::uint16_t kSigEcdsaSecp256r1Sha256 = 0x0403U;
    static constexpr std::uint16_t kSigRsaPssRsaeSha256 = 0x0804U;
    static constexpr std::size_t kRandomBytes = 32U;
    static constexpr std::size_t kSecretBytes = 32U;
    static constexpr std::size_t kRecordHeaderBytes = 5U;

    Tls13Handshake() noexcept = default;
    ~Tls13Handshake() noexcept;
    Tls13Handshake(const Tls13Handshake&) = delete;
    Tls13Handshake& operator=(const Tls13Handshake&) = delete;

    [[nodiscard]] Tls13HandshakeState State() const noexcept { return m_state; }
    [[nodiscard]] const Tls13PeerCertInfo& PeerCertInfo() const noexcept { return m_peerCert; }

    [[nodiscard]] foundation::Expected<std::size_t>
    BuildClientHello(std::string_view serverName,
                     std::span<const std::uint8_t, kRandomBytes> clientRandom,
                     std::span<const std::uint8_t, X25519Agreement::kKeyBytes> ephemeralPrivate,
                     std::span<std::uint8_t> outRecord) noexcept;
    [[nodiscard]] foundation::Status ProcessServerHello(std::span<const std::uint8_t> rec) noexcept
    {
        if (m_state != Tls13HandshakeState::ClientHelloSent)
        {
            return foundation::StatusCode::InvalidState;
        }
        std::array<std::uint8_t, 32U> srvPub{};
        std::span<const std::uint8_t> shHs{};
        auto st = tls13_wire::ParseHelloRecord(rec, kMsgServerHello, srvPub, shHs);
        if (st.is_ok())
        {
            m_transcript.Update(shHs);
            st = EstablishHandshakeKeys(srvPub, true);
        }
        m_state =
            st.is_ok() ? Tls13HandshakeState::ServerHelloProcessed : Tls13HandshakeState::Failed;
        return st;
    }
    [[nodiscard]] foundation::Status ProcessServerRecord(std::span<const std::uint8_t> tlsRecord,
                                                         const TlsPinValidator& pinValidator,
                                                         std::uint64_t currentEpochSec,
                                                         bool clockSynced, bool airplaneMode,
                                                         std::span<std::uint8_t> plaintextScratch,
                                                         std::span<std::uint8_t> hsReasmBuf,
                                                         std::size_t& hsReasmLen) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    BuildClientFinished(std::span<std::uint8_t> outClientFinishedRecord,
                        TlsRecordSession& outAppSession) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t> ProcessServerFlight(
        std::span<const std::uint8_t> serverFlightRecords, const TlsPinValidator& pinValidator,
        std::uint64_t currentEpochSec, bool clockSynced, bool airplaneMode,
        std::span<std::uint8_t> plaintextScratch, std::span<std::uint8_t> hsReasmBuf,
        std::span<std::uint8_t> outClientFinishedRecord, TlsRecordSession& outAppSession) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t> ServerProcessClientHello(
        std::span<const std::uint8_t> clientHelloRecord,
        std::span<const std::uint8_t, kRandomBytes> serverRandom,
        std::span<const std::uint8_t, X25519Agreement::kKeyBytes> serverPrivate,
        std::span<const std::uint8_t> serverLeafCertDer, std::span<std::uint8_t> outServerFlight,
        std::span<std::uint8_t> scratchBuf, TlsRecordSession& outAppSession) noexcept
    {
        Wipe();
        if (serverLeafCertDer.empty() || outServerFlight.size() < 127U ||
            scratchBuf.size() < 16U + serverLeafCertDer.size() + 36U)
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        std::array<std::uint8_t, 32U> cliPub{}, srvPub{};
        std::span<const std::uint8_t> chHs{};
        auto st = tls13_wire::ParseHelloRecord(clientHelloRecord, kMsgClientHello, cliPub, chHs);
        std::memcpy(m_localPrivate.data(), serverPrivate.data(), 32U);
        if (st.is_ok())
        {
            st = X25519Agreement::DerivePublicKey(m_localPrivate, srvPub);
        }
        if (!st.is_ok())
        {
            m_state = Tls13HandshakeState::Failed;
            return foundation::unexpected(st);
        }
        const std::array<std::uint8_t, 11U> shHdr = {0x16, 0x03, 0x03, 0x00, 0x5A, 0x02,
                                                     0x00, 0x00, 0x56, 0x03, 0x03};
        const std::array<std::uint8_t, 20U> shExt = {0x00, 0x13, 0x01, 0x00, 0x00, 0x2E, 0x00,
                                                     0x2B, 0x00, 0x02, 0x03, 0x04, 0x00, 0x33,
                                                     0x00, 0x24, 0x00, 0x1D, 0x00, 0x20};
        std::uint8_t* p = outServerFlight.data();
        std::memcpy(p, shHdr.data(), shHdr.size());
        std::memcpy(p + 11U, serverRandom.data(), 32U);
        std::memcpy(p + 43U, shExt.data(), shExt.size());
        std::memcpy(p + 63U, srvPub.data(), 32U);
        m_transcript.Reset();
        m_transcript.Update(chHs);
        m_transcript.Update(outServerFlight.subspan(5U, 90U));
        std::size_t off = 95U;
        st = EstablishHandshakeKeys(cliPub, false);
        if (st.is_ok())
        {
            st = SealServerFlightRecords(serverLeafCertDer, outServerFlight, off, scratchBuf);
        }
        if (st.is_ok())
        {
            st = Tls13KeySchedule::DeriveAppSecrets(m_masterSecret, m_transcript.DigestCurrent(),
                                                    m_clientAppSecret, m_serverAppSecret);
        }
        if (st.is_ok())
        {
            st = outAppSession.Initialize(m_clientAppSecret, m_serverAppSecret, false);
        }
        if (!st.is_ok())
        {
            m_state = Tls13HandshakeState::Failed;
            return foundation::unexpected(st);
        }
        m_state = Tls13HandshakeState::ServerHelloProcessed;
        return off;
    }

    [[nodiscard]] foundation::Status
    ServerVerifyClientFinished(std::span<const std::uint8_t> cfRecord) noexcept
    {
        if (m_state != Tls13HandshakeState::ServerHelloProcessed)
        {
            return foundation::StatusCode::InvalidState;
        }
        std::array<std::uint8_t, 64U> pt{};
        TlsContentType ct = TlsContentType::Invalid;
        const auto n = m_hsSession.OpenRecord(cfRecord, ct, pt);
        if (!n.has_value() || ct != TlsContentType::Handshake || *n != 36U ||
            pt[0U] != kMsgFinished)
        {
            m_state = Tls13HandshakeState::Failed;
            return foundation::StatusCode::AuthenticationFailed;
        }
        std::array<std::uint8_t, 32U> expected{};
        const auto st = Tls13KeySchedule::ComputeFinishedVerifyData(
            m_clientHsSecret, m_transcript.DigestCurrent(), expected);
        if (!st.is_ok() || !TlsPinValidator::ConstantTimeEquals(expected, {pt.data() + 4U, 32U}))
        {
            m_state = Tls13HandshakeState::Failed;
            return st.is_ok() ? foundation::StatusCode::AuthenticationFailed : st;
        }
        m_state = Tls13HandshakeState::Established;
        return foundation::StatusCode::Ok;
    }

    [[nodiscard]] static foundation::Status
    ExtractLeafCertInfo(std::span<const std::uint8_t> certHandshakeBody,
                        Tls13PeerCertInfo& outCertInfo) noexcept
    {
        return tls_der::ExtractLeafSpki(certHandshakeBody, outCertInfo);
    }

    void Wipe() noexcept
    {
        m_transcript.Wipe();
        m_hsSession.Wipe();
        m_peerCert = Tls13PeerCertInfo{};
        security::secure_zero_bytes(m_localPrivate);
        security::secure_zero_bytes(m_clientHsSecret);
        security::secure_zero_bytes(m_serverHsSecret);
        security::secure_zero_bytes(m_masterSecret);
        security::secure_zero_bytes(m_clientAppSecret);
        security::secure_zero_bytes(m_serverAppSecret);
        m_flightFlags = 0U;
        m_state = Tls13HandshakeState::Initial;
    }

private:
    [[nodiscard]] foundation::Status HandleServerHandshakeMsg(std::span<const std::uint8_t> msg,
                                                              const TlsPinValidator& pinValidator,
                                                              std::uint64_t currentEpochSec,
                                                              bool clockSynced,
                                                              bool airplaneMode) noexcept;
    [[nodiscard]] foundation::Status FeedServerHandshakeBytes(std::span<const std::uint8_t> bytes,
                                                              const TlsPinValidator& pinValidator,
                                                              std::uint64_t currentEpochSec,
                                                              bool clockSynced, bool airplaneMode,
                                                              std::span<std::uint8_t> hsReasmBuf,
                                                              std::size_t& hsReasmLen) noexcept;
    [[nodiscard]] foundation::Status
    EstablishHandshakeKeys(std::span<const std::uint8_t, 32U> peerPubKey, bool isClient) noexcept
    {
        std::array<std::uint8_t, 32U> shared{};
        security::ScopedMemoryZeroizer g{shared};
        auto st = X25519Agreement::ComputeSharedSecret(m_localPrivate, peerPubKey, shared);
        if (st.is_ok())
        {
            st = Tls13KeySchedule::DeriveHandshakeSecrets(shared, m_transcript.DigestCurrent(),
                                                          m_clientHsSecret, m_serverHsSecret,
                                                          m_masterSecret);
        }
        return st.is_ok() ? m_hsSession.Initialize(m_clientHsSecret, m_serverHsSecret, isClient)
                          : st;
    }
    [[nodiscard]] foundation::Status
    SealServerFlightRecords(std::span<const std::uint8_t> certDer,
                            std::span<std::uint8_t> outFlight, std::size_t& off,
                            std::span<std::uint8_t> scratch) noexcept
    {
        auto push = [&](std::span<const std::uint8_t> hs) -> foundation::Status
        {
            m_transcript.Update(hs);
            const auto n =
                m_hsSession.SealRecord(TlsContentType::Handshake, hs, outFlight.subspan(off));
            if (n.has_value())
            {
                off += *n;
            }
            return n.has_value() ? foundation::StatusCode::Ok : n.error();
        };
        const std::array<std::uint8_t, 6U> ee{kMsgEncryptedExtensions, 0U, 0U, 2U, 0U, 0U};
        if (const auto st = push(ee); !st.is_ok())
        {
            return st;
        }
        std::size_t fl = 0U;
        scratch[fl++] = kMsgCertificate;
        tls13_wire::WriteU24(scratch.data() + fl, 9U + certDer.size());
        fl += 3U;
        scratch[fl++] = 0U;
        tls13_wire::WriteU24(scratch.data() + fl, 5U + certDer.size());
        fl += 3U;
        tls13_wire::WriteU24(scratch.data() + fl, certDer.size());
        fl += 3U;
        std::memcpy(scratch.data() + fl, certDer.data(), certDer.size());
        fl += certDer.size();
        scratch[fl++] = 0U;
        scratch[fl++] = 0U;
        if (const auto st = push(scratch.subspan(0U, fl)); !st.is_ok())
        {
            return st;
        }
        const std::array<std::uint8_t, 12U> cv{
            kMsgCertificateVerify, 0, 0, 8, 4, 3, 0, 4, 1, 2, 3, 4};
        if (const auto st = push(cv); !st.is_ok())
        {
            return st;
        }
        std::array<std::uint8_t, 36U> sf{kMsgFinished, 0U, 0U, 32U};
        const auto st = Tls13KeySchedule::ComputeFinishedVerifyData(
            m_serverHsSecret, m_transcript.DigestCurrent(),
            std::span<std::uint8_t, 32U>{sf.data() + 4U, 32U});
        return st.is_ok() ? push(sf) : st;
    }

    Tls13HandshakeState m_state{Tls13HandshakeState::Initial};
    Tls13Transcript m_transcript{};
    TlsRecordSession m_hsSession{};
    Tls13PeerCertInfo m_peerCert{};
    std::array<std::uint8_t, X25519Agreement::kKeyBytes> m_localPrivate{};
    std::array<std::uint8_t, kSecretBytes> m_clientHsSecret{};
    std::array<std::uint8_t, kSecretBytes> m_serverHsSecret{};
    std::array<std::uint8_t, kSecretBytes> m_masterSecret{};
    std::array<std::uint8_t, kSecretBytes> m_clientAppSecret{};
    std::array<std::uint8_t, kSecretBytes> m_serverAppSecret{};
    std::uint8_t m_flightFlags{0U};
};

} // namespace gbx::api::networking
