/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TlsRecordSession.hpp
 *
 * Zero-heap RFC 8446 TLS 1.3 AEAD record layer using AES-256-GCM and
 * HKDF-Expand-Label. Fails closed and zeroes output buffers on error.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

#include "gbx/Api/Security/Aes256Cipher.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

/// @brief TLS 1.3 inner content type byte appended before AEAD sealing.
enum class TlsContentType : std::uint8_t
{
    Invalid = 0U,
    ChangeCipherSpec = 20U,
    Alert = 21U,
    Handshake = 22U,
    ApplicationData = 23U,
};

/// @brief Zero-heap RFC 8446 section 5.2/7.3 TLS 1.3 AEAD record layer using AES-256-GCM and
/// HKDF-Expand-Label ("key", "iv", "traffic upd"). Fails closed and zeroes output on error.
class TlsRecordSession
{
public:
    static constexpr std::size_t kSecretBytes = 32U;
    static constexpr std::size_t kKeyBytes = security::Aes256Cipher::kKeyBytes;
    static constexpr std::size_t kIvBytes = security::Aes256Cipher::kNonceBytes;
    static constexpr std::size_t kTagBytes = security::Aes256Cipher::kTagBytes;
    static constexpr std::size_t kHeaderBytes = 5U;
    static constexpr std::size_t kMaxPlaintextBytes = 16384U;
    static constexpr std::uint8_t kCompatRecordType = 0x17U;
    static constexpr std::uint8_t kCompatVersionMajor = 0x03U;
    static constexpr std::uint8_t kCompatVersionMinor = 0x03U;
    static constexpr std::uint64_t kMaxSequence = std::numeric_limits<std::uint64_t>::max();

    TlsRecordSession() noexcept = default;
    ~TlsRecordSession() noexcept;

    TlsRecordSession(const TlsRecordSession&) = delete;
    TlsRecordSession& operator=(const TlsRecordSession&) = delete;
    TlsRecordSession(TlsRecordSession&&) = delete;
    TlsRecordSession& operator=(TlsRecordSession&&) = delete;

    /// @brief Derives send/receive traffic keys and IVs from the 32-byte RFC 8446 traffic secrets.
    [[nodiscard]] foundation::Status Initialize(std::span<const std::uint8_t> clientTrafficSecret,
                                                std::span<const std::uint8_t> serverTrafficSecret,
                                                bool isClient) noexcept;

    /// @brief Protects plaintext into outRecord: [5B header][encrypted(plaintext || type)][16B
    /// tag]. Returns the total TLS record length written to outRecord.
    [[nodiscard]] foundation::Expected<std::size_t>
    SealRecord(TlsContentType contentType, std::span<const std::uint8_t> plaintext,
               std::span<std::uint8_t> outRecord) noexcept;

    /// @brief Authenticates and decrypts a complete TLS 1.3 record into outPlaintext.
    /// outPlaintext must hold at least record.size() - kHeaderBytes - kTagBytes bytes.
    /// Zeroes outPlaintext on any validation or authentication failure.
    [[nodiscard]] foundation::Expected<std::size_t>
    OpenRecord(std::span<const std::uint8_t> record, TlsContentType& outContentType,
               std::span<std::uint8_t> outPlaintext) noexcept;

    /// @brief Performs RFC 8446 section 7.2 traffic key rotation and resets the rotated sequence.
    [[nodiscard]] foundation::Status KeyUpdate(bool updateSend, bool updateRecv) noexcept;

    void Wipe() noexcept;

    [[nodiscard]] bool IsInitialized() const noexcept { return m_initialized; }
    [[nodiscard]] std::uint64_t SendSequence() const noexcept { return m_sendSeq; }
    [[nodiscard]] std::uint64_t RecvSequence() const noexcept { return m_recvSeq; }

private:
    [[nodiscard]] static foundation::Status
    DeriveKeyIv(std::span<const std::uint8_t> secret, security::Aes256Cipher& outCipher,
                std::span<std::uint8_t, kIvBytes> outIv) noexcept;

    [[nodiscard]] static foundation::Status
    RotateDirection(std::array<std::uint8_t, kSecretBytes>& secret, security::Aes256Cipher& cipher,
                    std::array<std::uint8_t, kIvBytes>& iv, std::uint64_t& sequence) noexcept;

    static void BuildNonce(std::span<const std::uint8_t, kIvBytes> staticIv, std::uint64_t sequence,
                           std::span<std::uint8_t, kIvBytes> outNonce) noexcept;

    std::array<std::uint8_t, kSecretBytes> m_sendSecret{};
    std::array<std::uint8_t, kSecretBytes> m_recvSecret{};
    std::array<std::uint8_t, kIvBytes> m_sendIv{};
    std::array<std::uint8_t, kIvBytes> m_recvIv{};
    security::Aes256Cipher m_sendCipher{};
    security::Aes256Cipher m_recvCipher{};
    std::uint64_t m_sendSeq{0ULL};
    std::uint64_t m_recvSeq{0ULL};
    bool m_initialized{false};
};

} // namespace gbx::api::networking
