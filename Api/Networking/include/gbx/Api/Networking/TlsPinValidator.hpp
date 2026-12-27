/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   TlsPinValidator.hpp
 *
 * Constant-time SPKI SHA-256 certificate pin validator supporting rotation
 * backup pins, clock-synced expiry enforcement, RF gating, and checkpointing.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Security/EcdsaP256.hpp"
#include "gbx/Api/Security/Sha256Engine.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

using SpkiSha256Digest = std::array<std::uint8_t, 32U>;

/// @brief Single pinned SubjectPublicKeyInfo SHA-256 entry with optional validity window.
struct TlsPinEntry
{
    SpkiSha256Digest digest{};
    std::uint64_t notBeforeEpochSec{0ULL};
    std::uint64_t notAfterEpochSec{0ULL};
    bool isBackup{false};
    bool active{false};
};

/// @brief Peer certificate and system state inputs evaluated by TlsPinValidator.
struct TlsPeerCheckInput
{
    SpkiSha256Digest peerSpki{};
    std::uint64_t certNotBeforeEpochSec{0ULL};
    std::uint64_t certNotAfterEpochSec{0ULL};
    std::uint64_t currentEpochSec{0ULL};
    bool clockSynced{false};
    bool airplaneModeActive{false};
};

/// @brief Outcome of a TLS SPKI pin and validity-window check.
enum class TlsPinVerdict : std::uint8_t
{
    AcceptedPrimary = 0U,
    AcceptedBackup = 1U,
    RejectedAirplaneMode = 2U,
    RejectedClockUnsynced = 3U,
    RejectedNoPins = 4U,
    RejectedCertNotYetValid = 5U,
    RejectedCertExpired = 6U,
    RejectedPinWindowExpired = 7U,
    RejectedPinMismatch = 8U,
};

/// @brief Verdict plus matched slot index returned by TlsPinValidator::Validate.
struct TlsPinCheckResult
{
    TlsPinVerdict verdict{TlsPinVerdict::RejectedPinMismatch};
    std::uint8_t matchedSlot{0U};

    [[nodiscard]] constexpr bool IsAccepted() const noexcept
    {
        return verdict == TlsPinVerdict::AcceptedPrimary ||
               verdict == TlsPinVerdict::AcceptedBackup;
    }
};

/// @brief Constant-time SPKI SHA-256 pin validator with rotation backup pins,
/// clock-synced expiry enforcement, Airplane RF gating, and CRC-32 checkpointing.
class TlsPinValidator
{
public:
    static constexpr std::size_t kMaxPins = 4U;
    static constexpr std::uint32_t kCheckpointMagic = 0x5450494EU; // "TPIN"
    static constexpr std::uint32_t kCheckpointSchema = 1U;
    static constexpr std::size_t kPinRecordBytes = 50U;
    static constexpr std::size_t kMaxCheckpointBytes = 16U + 4U + (kMaxPins * kPinRecordBytes);

    TlsPinValidator() noexcept = default;

    void Clear() noexcept;
    void SetRequireClockSync(bool required) noexcept { m_requireClockSync = required; }
    [[nodiscard]] bool RequiresClockSync() const noexcept { return m_requireClockSync; }
    [[nodiscard]] std::size_t PinCount() const noexcept { return m_pinCount; }
    [[nodiscard]] bool HasRotationBackup() const noexcept;

    [[nodiscard]] foundation::Status AddPin(const SpkiSha256Digest& digest, bool isBackup = false,
                                            std::uint64_t notBeforeEpochSec = 0ULL,
                                            std::uint64_t notAfterEpochSec = 0ULL) noexcept;

    [[nodiscard]] TlsPinCheckResult Validate(const TlsPeerCheckInput& input) const noexcept;

    [[nodiscard]] foundation::Status Enforce(const TlsPeerCheckInput& input) const noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    SealCheckpoint(std::span<std::uint8_t> destination) const noexcept;

    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    [[nodiscard]] static bool ConstantTimeEquals(std::span<const std::uint8_t> lhs,
                                                 std::span<const std::uint8_t> rhs) noexcept;

    [[nodiscard]] static foundation::Expected<SpkiSha256Digest>
    ParsePinHex(std::string_view hexText) noexcept;

    [[nodiscard]] static foundation::Expected<SpkiSha256Digest>
    ParsePinBase64(std::string_view b64) noexcept
    {
        constexpr foundation::Status kBad{foundation::StatusCode::InvalidArgument};
        if (b64.size() == 51U && (b64[6U] == ':' || b64[6U] == '/') &&
            (b64[0U] == 's' || b64[0U] == 'S') && (b64[1U] == 'h' || b64[1U] == 'H') &&
            (b64[2U] == 'a' || b64[2U] == 'A') && b64[3U] == '2' && b64[4U] == '5' &&
            b64[5U] == '6')
        {
            b64.remove_prefix(7U);
        }
        if (b64.size() == 44U && b64[43U] == '=')
        {
            b64.remove_suffix(1U);
        }
        if (b64.size() != 43U)
        {
            return foundation::unexpected(kBad);
        }
        SpkiSha256Digest out{};
        std::uint32_t acc = 0U;
        int bits = 0;
        std::size_t outPos = 0U;
        for (const char ch : b64)
        {
            const int v = (ch >= 'A' && ch <= 'Z')   ? (ch - 'A')
                          : (ch >= 'a' && ch <= 'z') ? (26 + ch - 'a')
                          : (ch >= '0' && ch <= '9') ? (52 + ch - '0')
                          : (ch == '+')              ? 62
                          : (ch == '/')              ? 63
                                                     : -1;
            if (v < 0)
            {
                return foundation::unexpected(kBad);
            }
            acc = (acc << 6U) | static_cast<std::uint32_t>(v);
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                out[outPos++] = static_cast<std::uint8_t>((acc >> bits) & 0xFFU);
            }
        }
        return (outPos == out.size() && ((acc & 0x03U) == 0U))
                   ? foundation::Expected<SpkiSha256Digest>{out}
                   : foundation::unexpected(kBad);
    }

    [[nodiscard]] static foundation::Expected<SpkiSha256Digest>
    ParsePin(std::string_view pinText) noexcept
    {
        const auto hex = ParsePinHex(pinText);
        return hex.has_value() ? hex : ParsePinBase64(pinText);
    }

private:
    [[nodiscard]] static bool IsAllZero(const SpkiSha256Digest& digest) noexcept;

    std::array<TlsPinEntry, kMaxPins> m_pins{};
    std::size_t m_pinCount{0U};
    bool m_requireClockSync{true};
};

/// @brief Extracted X.509 leaf certificate SPKI SHA-256 digest and UTC validity bounds.
struct TlsLeafCertInfo
{
    SpkiSha256Digest spkiSha256{};
    std::uint64_t notBeforeEpochSec{0ULL};
    std::uint64_t notAfterEpochSec{0ULL};
    std::array<std::uint8_t, 65U> ecP256PubKey{};
    bool hasEcP256PubKey{false};
};

namespace tls_der
{
struct Tlv
{
    std::uint8_t tag{0U};
    std::size_t start{0U};
    std::size_t valStart{0U};
    std::size_t valEnd{0U};
};

[[nodiscard]] inline bool ReadTlv(std::span<const std::uint8_t> d, std::size_t& pos,
                                  std::size_t end, Tlv& out) noexcept
{
    if (pos >= end || end > d.size())
    {
        return false;
    }
    out.start = pos;
    out.tag = d[pos++];
    if (pos >= end)
    {
        return false;
    }
    const std::uint8_t lb = d[pos++];
    std::size_t len = lb;
    if (lb == 0x81U && pos < end && d[pos] >= 0x80U)
    {
        len = d[pos++];
    }
    else if (lb == 0x82U && (end - pos) >= 2U)
    {
        len = foundation::read_big_endian_u16(d.data() + pos);
        pos += 2U;
        if (len < 0x100U)
        {
            return false;
        }
    }
    else if (lb >= 0x80U)
    {
        return false;
    }
    if (len > end - pos)
    {
        return false;
    }
    out.valStart = pos;
    out.valEnd = pos + len;
    pos = out.valEnd;
    return true;
}

[[nodiscard]] inline bool ParseDigits(std::span<const std::uint8_t> s, std::size_t off,
                                      std::size_t n, int& out) noexcept
{
    int v = 0;
    for (std::size_t i = 0U; i < n; ++i)
    {
        const std::uint8_t c = s[off + i];
        if (c < '0' || c > '9')
        {
            return false;
        }
        v = (v * 10) + (c - '0');
    }
    out = v;
    return true;
}

[[nodiscard]] inline bool ParseTime(std::span<const std::uint8_t> d, std::size_t& pos,
                                    std::size_t end, std::uint64_t& outEpoch) noexcept
{
    Tlv tlv{};
    if (!ReadTlv(d, pos, end, tlv) || (tlv.tag != 0x17U && tlv.tag != 0x18U))
    {
        return false;
    }
    const auto s = d.subspan(tlv.valStart, tlv.valEnd - tlv.valStart);
    const std::size_t yLen = (tlv.tag == 0x17U) ? 2U : 4U;
    int yr = 0, mo = 0, dy = 0, hr = 0, mi = 0, se = 0;
    if (s.size() != yLen + 11U || s.back() != 'Z' || !ParseDigits(s, 0U, yLen, yr) ||
        !ParseDigits(s, yLen, 2U, mo) || !ParseDigits(s, yLen + 2U, 2U, dy) ||
        !ParseDigits(s, yLen + 4U, 2U, hr) || !ParseDigits(s, yLen + 6U, 2U, mi) ||
        !ParseDigits(s, yLen + 8U, 2U, se))
    {
        return false;
    }
    yr += (yLen == 2U) ? ((yr >= 50) ? 1900 : 2000) : 0;
    if (mo < 1 || mo > 12 || dy < 1 || dy > 31 || hr > 23 || mi > 59 || se > 60)
    {
        return false;
    }
    const std::int64_t y = static_cast<std::int64_t>(yr) - ((mo <= 2) ? 1 : 0);
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - (era * 400);
    const std::int64_t doy = (((153 * (mo + (mo > 2 ? -3 : 9))) + 2) / 5) + dy - 1;
    const std::int64_t days = (era * 146097) + (yoe * 365) + (yoe / 4) - (yoe / 100) + doy - 719468;
    const std::int64_t sec = (days * 86400LL) + (hr * 3600LL) + (mi * 60LL) + se;
    outEpoch = (sec > 0) ? static_cast<std::uint64_t>(sec) : 0ULL;
    return true;
}

[[nodiscard]] inline foundation::Status ExtractLeafSpki(std::span<const std::uint8_t> certBody,
                                                        TlsLeafCertInfo& outInfo) noexcept
{
    outInfo = TlsLeafCertInfo{};
    if (certBody.size() < 8U || certBody[0U] > certBody.size() - 7U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    const std::uint8_t* q = certBody.data() + 1U + certBody[0U];
    const auto u24 = [](const std::uint8_t* p)
    { return (std::size_t{p[0]} << 16U) | (std::size_t{p[1]} << 8U) | std::size_t{p[2]}; };
    const std::size_t listLen = u24(q), rem = certBody.size() - (1U + certBody[0U] + 3U);
    if (listLen < 5U || listLen > rem || u24(q + 3U) == 0U || u24(q + 3U) > listLen - 3U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    const auto der = std::span<const std::uint8_t>{q + 6U, u24(q + 3U)};
    std::size_t dp = 0U;
    Tlv cert{}, tbs{}, sk{}, val{}, spki{};
    if (!ReadTlv(der, dp, der.size(), cert) || cert.tag != 0x30U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    dp = cert.valStart;
    if (!ReadTlv(der, dp, cert.valEnd, tbs) || tbs.tag != 0x30U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    dp = tbs.valStart;
    if (dp < tbs.valEnd && der[dp] == 0xA0U && !ReadTlv(der, dp, tbs.valEnd, sk))
    {
        return foundation::StatusCode::MalformedPayload;
    }
    if (!ReadTlv(der, dp, tbs.valEnd, sk) || sk.tag != 0x02U || !ReadTlv(der, dp, tbs.valEnd, sk) ||
        sk.tag != 0x30U || !ReadTlv(der, dp, tbs.valEnd, sk) || sk.tag != 0x30U ||
        !ReadTlv(der, dp, tbs.valEnd, val) || val.tag != 0x30U ||
        !ReadTlv(der, dp, tbs.valEnd, sk) || sk.tag != 0x30U ||
        !ReadTlv(der, dp, tbs.valEnd, spki) || spki.tag != 0x30U)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    std::size_t vp = val.valStart;
    if (!ParseTime(der, vp, val.valEnd, outInfo.notBeforeEpochSec) ||
        !ParseTime(der, vp, val.valEnd, outInfo.notAfterEpochSec))
    {
        return foundation::StatusCode::MalformedPayload;
    }
    const auto spkiSpan = der.subspan(spki.start, spki.valEnd - spki.start);
    outInfo.spkiSha256 = security::Sha256Engine::Compute(spkiSpan);
    outInfo.hasEcP256PubKey = security::ExtractP256SpkiPublicKey(spkiSpan, outInfo.ecP256PubKey);
    return foundation::StatusCode::Ok;
}
} // namespace tls_der

} // namespace gbx::api::networking
