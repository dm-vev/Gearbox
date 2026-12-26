/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiNetworking
 * File:   Tls13Handshake.hpp
 *
 * RFC 8446 TLS 1.3 client handshake FSM with X25519 key exchange and SPKI pinning.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Networking/TlsPinValidator.hpp"
#include "gbx/Api/Networking/TlsRecordSession.hpp"
#include "gbx/Api/Networking/X25519Agreement.hpp"
#include "gbx/Api/Security/Sha256Engine.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

enum class Tls13HandshakeState : std::uint8_t
{
    Initial = 0U,
    ClientHelloSent = 1U,
    ServerHelloProcessed = 2U,
    Established = 3U,
    Failed = 4U,
};

struct Tls13PeerCertInfo
{
    SpkiSha256Digest spkiSha256{};
    std::uint64_t notBeforeEpochSec{0ULL};
    std::uint64_t notAfterEpochSec{0ULL};
};

// RFC 8446 TLS 1.3 handshake state machine (X25519 + HKDF-SHA256 + Finished MAC +
// SPKI pin validation) that initializes a TlsRecordSession for AES-256-GCM traffic.
class Tls13Handshake
{
public:
    static constexpr std::uint16_t kTlsVersion13 = 0x0304U;
    static constexpr std::uint16_t kCipherAes256GcmSha256 = 0x1302U;
    static constexpr std::uint16_t kGroupX25519 = 0x001DU;
    static constexpr std::uint8_t kMsgClientHello = 1U;
    static constexpr std::uint8_t kMsgServerHello = 2U;
    static constexpr std::uint8_t kMsgFinished = 20U;
    static constexpr std::size_t kRandomBytes = 32U;
    static constexpr std::size_t kSecretBytes = 32U;

    Tls13Handshake() noexcept = default;
    ~Tls13Handshake() noexcept;

    Tls13Handshake(const Tls13Handshake&) = delete;
    Tls13Handshake& operator=(const Tls13Handshake&) = delete;

    [[nodiscard]] Tls13HandshakeState State() const noexcept { return m_state; }

    [[nodiscard]] foundation::Expected<std::size_t>
    BuildClientHello(std::string_view serverName,
                     std::span<const std::uint8_t, kRandomBytes> clientRandom,
                     std::span<const std::uint8_t, X25519Agreement::kKeyBytes> ephemeralPrivate,
                     std::span<std::uint8_t> outHandshakeMsg) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t> ServerProcessClientHello(
        std::span<const std::uint8_t> clientHelloMsg,
        std::span<const std::uint8_t, kRandomBytes> serverRandom,
        std::span<const std::uint8_t, X25519Agreement::kKeyBytes> serverPrivate,
        std::span<std::uint8_t> outServerHelloMsg, std::span<std::uint8_t> outServerFinishedMsg,
        TlsRecordSession& outRecordSession) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t> ClientProcessServerFlight(
        std::span<const std::uint8_t> serverHelloMsg,
        std::span<const std::uint8_t> serverFinishedMsg, const TlsPinValidator& pinValidator,
        const Tls13PeerCertInfo& peerCert, std::uint64_t currentEpochSec, bool clockSynced,
        bool airplaneMode, std::span<std::uint8_t> outClientFinishedMsg,
        TlsRecordSession& outRecordSession) noexcept;

    [[nodiscard]] foundation::Status
    ServerVerifyClientFinished(std::span<const std::uint8_t> clientFinishedMsg) noexcept;

    void Wipe() noexcept;

private:
    [[nodiscard]] foundation::Status
    DeriveKeySchedule(std::span<const std::uint8_t, X25519Agreement::kKeyBytes> sharedSecret,
                      std::span<const std::uint8_t, kSecretBytes> helloTranscriptHash) noexcept;

    [[nodiscard]] static foundation::Status
    DeriveSecret(std::span<const std::uint8_t, kSecretBytes> secret, std::string_view label,
                 std::span<const std::uint8_t> transcriptHash,
                 std::span<std::uint8_t, kSecretBytes> outSecret) noexcept;

    [[nodiscard]] static foundation::Status
    ComputeFinishedVerifyData(std::span<const std::uint8_t, kSecretBytes> baseSecret,
                              std::span<const std::uint8_t, kSecretBytes> transcriptHash,
                              std::span<std::uint8_t, kSecretBytes> outVerifyData) noexcept;

    Tls13HandshakeState m_state{Tls13HandshakeState::Initial};
    security::Sha256Engine m_transcript{};
    std::array<std::uint8_t, 224U> m_clientHelloBuf{};
    std::size_t m_clientHelloLen{0U};
    std::array<std::uint8_t, X25519Agreement::kKeyBytes> m_localPrivate{};
    std::array<std::uint8_t, kSecretBytes> m_clientHsSecret{};
    std::array<std::uint8_t, kSecretBytes> m_serverHsSecret{};
    std::array<std::uint8_t, kSecretBytes> m_masterSecret{};
    std::array<std::uint8_t, kSecretBytes> m_clientAppSecret{};
    std::array<std::uint8_t, kSecretBytes> m_serverAppSecret{};
};

} // namespace gbx::api::networking
