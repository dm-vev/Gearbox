/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TlsRecordSession.hpp
 *
 * Zero-heap RFC 8446 TLS 1.3 AEAD record layer using TLS_AES_128_GCM_SHA256
 * (0x1301) and HKDF-Expand-Label. Fails closed and zeroes output buffers on error.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>

#include "gbx/Api/Networking/Tls13KeySchedule.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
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

/// @brief Zero-heap RFC 8446 section 5.2/7.3 TLS 1.3 AEAD record layer using
/// TLS_AES_128_GCM_SHA256 (0x1301) and HKDF-Expand-Label ("key", "iv", "traffic upd").
class TlsRecordSession
{
public:
    static constexpr std::size_t kSecretBytes = 32U;
    static constexpr std::size_t kKeyBytes = Tls13Aes128Gcm::kKeyBytes;
    static constexpr std::size_t kIvBytes = Tls13Aes128Gcm::kNonceBytes;
    static constexpr std::size_t kTagBytes = Tls13Aes128Gcm::kTagBytes;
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

    /// @brief Derives send/receive AES-128-GCM keys and IVs from 32-byte RFC 8446 secrets.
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
    DeriveKeyIv(std::span<const std::uint8_t> secret, Tls13Aes128Gcm& outCipher,
                std::span<std::uint8_t, kIvBytes> outIv) noexcept;

    [[nodiscard]] static foundation::Status
    RotateDirection(std::array<std::uint8_t, kSecretBytes>& secret, Tls13Aes128Gcm& cipher,
                    std::array<std::uint8_t, kIvBytes>& iv, std::uint64_t& sequence) noexcept;

    static void BuildNonce(std::span<const std::uint8_t, kIvBytes> staticIv, std::uint64_t sequence,
                           std::span<std::uint8_t, kIvBytes> outNonce) noexcept;

    std::array<std::uint8_t, kSecretBytes> m_sendSecret{};
    std::array<std::uint8_t, kSecretBytes> m_recvSecret{};
    std::array<std::uint8_t, kIvBytes> m_sendIv{};
    std::array<std::uint8_t, kIvBytes> m_recvIv{};
    Tls13Aes128Gcm m_sendCipher{};
    Tls13Aes128Gcm m_recvCipher{};
    std::uint64_t m_sendSeq{0ULL};
    std::uint64_t m_recvSeq{0ULL};
    bool m_initialized{false};
};

namespace tls13_wire
{
constexpr std::uint16_t kTlsVersion13 = 0x0304U;
constexpr std::uint16_t kTlsLegacyVersion = 0x0303U;
constexpr std::uint16_t kCipherAes128GcmSha256 = 0x1301U;
constexpr std::uint16_t kGroupX25519 = 0x001DU;
constexpr std::uint8_t kRecordHandshake = 0x16U;
constexpr std::uint8_t kMsgClientHello = 1U;
constexpr std::uint8_t kMsgServerHello = 2U;
constexpr std::uint16_t kExtSupportedVersions = 0x002BU;
constexpr std::uint16_t kExtKeyShare = 0x0033U;
constexpr std::array<std::uint8_t, 32U> kHrrRandom = {
    0xCFU, 0x21U, 0xADU, 0x74U, 0xE5U, 0x9AU, 0x61U, 0x11U, 0xBEU, 0x1DU, 0x8CU,
    0x02U, 0x1EU, 0x65U, 0xB8U, 0x91U, 0xC2U, 0xA2U, 0x11U, 0x16U, 0x7AU, 0xBBU,
    0x8CU, 0x5EU, 0x07U, 0x9EU, 0x09U, 0xE2U, 0xC8U, 0xA8U, 0x33U, 0x9CU};

[[nodiscard]] inline std::size_t ReadU24(const std::uint8_t* p) noexcept
{
    return (static_cast<std::size_t>(p[0U]) << 16U) | (static_cast<std::size_t>(p[1U]) << 8U) |
           static_cast<std::size_t>(p[2U]);
}

inline void WriteU24(std::uint8_t* p, std::size_t v) noexcept
{
    p[0U] = static_cast<std::uint8_t>((v >> 16U) & 0xFFU);
    p[1U] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
    p[2U] = static_cast<std::uint8_t>(v & 0xFFU);
}

inline void WriteExtHdr(std::uint8_t* p, std::uint16_t type, std::uint16_t len) noexcept
{
    foundation::write_big_endian_u16(p, type);
    foundation::write_big_endian_u16(p + 2U, len);
}

[[nodiscard]] inline bool IsIpLiteral(std::string_view host) noexcept
{
    bool nonDigitDot = false;
    for (const char ch : host)
    {
        if (ch == ':')
        {
            return true;
        }
        nonDigitDot = nonDigitDot || !((ch >= '0' && ch <= '9') || ch == '.');
    }
    return !host.empty() && !nonDigitDot;
}

[[nodiscard]] inline foundation::Status ParseHelloExts(std::span<const std::uint8_t> exts,
                                                       bool isServer,
                                                       std::span<std::uint8_t, 32U> outKey) noexcept
{
    bool gotVer = false, gotKey = false;
    for (std::size_t off = 0U; off < exts.size();)
    {
        if (exts.size() - off < 4U)
        {
            return foundation::StatusCode::MalformedPayload;
        }
        const std::uint16_t et = foundation::read_big_endian_u16(exts.data() + off);
        const std::uint16_t el = foundation::read_big_endian_u16(exts.data() + off + 2U);
        off += 4U;
        if (el > exts.size() - off)
        {
            return foundation::StatusCode::MalformedPayload;
        }
        const auto ev = exts.subspan(off, el);
        off += el;
        if (et == kExtSupportedVersions && isServer && el == 2U)
        {
            gotVer = (foundation::read_big_endian_u16(ev.data()) == kTlsVersion13);
        }
        else if (et == kExtSupportedVersions && !isServer && el >= 3U && ev[0U] == el - 1U)
        {
            for (std::size_t i = 1U; i + 1U < el; i += 2U)
            {
                gotVer =
                    gotVer || (foundation::read_big_endian_u16(ev.data() + i) == kTlsVersion13);
            }
        }
        else if (et == kExtKeyShare && isServer && el == 36U &&
                 foundation::read_big_endian_u16(ev.data()) == kGroupX25519 &&
                 foundation::read_big_endian_u16(ev.data() + 2U) == 32U)
        {
            std::memcpy(outKey.data(), ev.data() + 4U, 32U);
            gotKey = true;
        }
        else if (et == kExtKeyShare && !isServer && el >= 6U)
        {
            for (std::size_t p = 2U; p + 4U <= el;)
            {
                const auto g = foundation::read_big_endian_u16(ev.data() + p);
                const auto kl = foundation::read_big_endian_u16(ev.data() + p + 2U);
                p += 4U;
                if (kl > el - p)
                {
                    return foundation::StatusCode::MalformedPayload;
                }
                if (g == kGroupX25519 && kl == 32U)
                {
                    std::memcpy(outKey.data(), ev.data() + p, 32U);
                    gotKey = true;
                }
                p += kl;
            }
        }
    }
    return (gotVer && gotKey) ? foundation::StatusCode::Ok : foundation::StatusCode::ProtocolError;
}

[[nodiscard]] inline foundation::Status
ParseHelloSuites(std::span<const std::uint8_t> hs, std::uint8_t msgType, std::size_t& p) noexcept
{
    if (msgType == kMsgServerHello)
    {
        if (hs.size() - p < 5U ||
            foundation::read_big_endian_u16(hs.data() + p) != kCipherAes128GcmSha256 ||
            hs[p + 2U] != 0U)
        {
            return foundation::StatusCode::ProtocolError;
        }
        p += 3U;
        return foundation::StatusCode::Ok;
    }
    if (hs.size() - p < 2U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    const std::size_t csLen = foundation::read_big_endian_u16(hs.data() + p);
    p += 2U;
    bool has1301 = false;
    if (csLen == 0U || (csLen % 2U) != 0U || csLen > hs.size() - p)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    for (std::size_t i = 0U; i < csLen; i += 2U)
    {
        has1301 = has1301 ||
                  (foundation::read_big_endian_u16(hs.data() + p + i) == kCipherAes128GcmSha256);
    }
    p += csLen;
    if (!has1301 || p >= hs.size() || hs[p] > hs.size() - p - 1U)
    {
        return foundation::StatusCode::ProtocolError;
    }
    p += 1U + hs[p];
    return foundation::StatusCode::Ok;
}

[[nodiscard]] inline foundation::Status
ParseHelloRecord(std::span<const std::uint8_t> rec, std::uint8_t msgType,
                 std::span<std::uint8_t, 32U> outPeerKey,
                 std::span<const std::uint8_t>& outHs) noexcept
{
    if (rec.size() < 9U || rec[0U] != kRecordHandshake || rec[1U] != 0x03U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    const std::size_t recLen = foundation::read_big_endian_u16(rec.data() + 3U);
    if (recLen + 5U != rec.size() || rec[5U] != msgType)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    outHs = rec.subspan(5U, recLen);
    if (outHs.size() < 40U || ReadU24(outHs.data() + 1U) + 4U != outHs.size() ||
        foundation::read_big_endian_u16(outHs.data() + 4U) != kTlsLegacyVersion)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    if (msgType == kMsgServerHello && std::memcmp(outHs.data() + 6U, kHrrRandom.data(), 32U) == 0)
    {
        return foundation::StatusCode::ProtocolError;
    }
    std::size_t p = 38U;
    const std::size_t sidLen = outHs[p++];
    if (sidLen > 32U || sidLen > outHs.size() - p)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    p += sidLen;
    if (const auto st = ParseHelloSuites(outHs, msgType, p); !st.is_ok())
    {
        return st;
    }
    if (outHs.size() - p < 2U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    const std::size_t extLen = foundation::read_big_endian_u16(outHs.data() + p);
    p += 2U;
    return (extLen == outHs.size() - p)
               ? ParseHelloExts(outHs.subspan(p, extLen), msgType == kMsgServerHello, outPeerKey)
               : foundation::StatusCode::MalformedPayload;
}
} // namespace tls13_wire

} // namespace gbx::api::networking
