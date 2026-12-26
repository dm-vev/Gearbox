/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   DnsWireCodec.hpp
 *
 * Bounded RFC 1035 DNS wire-format codec with hostname validation and
 * compression-pointer loop guards. Zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

/// @brief Supported RFC 1035 DNS resource record types.
enum class DnsRecordType : std::uint16_t
{
    A = 1U,
    Ns = 2U,
    Cname = 5U,
    Ptr = 12U,
    Txt = 16U,
    Aaaa = 28U,
};

/// @brief DNS query/record class.
enum class DnsClass : std::uint16_t
{
    Internet = 1U,
};

/// @brief Decoded 12-byte RFC 1035 DNS message header.
struct DnsWireHeader
{
    std::uint16_t id{0U};
    std::uint16_t flags{0U};
    std::uint16_t questionCount{0U};
    std::uint16_t answerCount{0U};
    std::uint16_t authorityCount{0U};
    std::uint16_t additionalCount{0U};

    [[nodiscard]] constexpr bool IsResponse() const noexcept { return (flags & 0x8000U) != 0U; }
    [[nodiscard]] constexpr bool IsTruncated() const noexcept { return (flags & 0x0200U) != 0U; }
    [[nodiscard]] constexpr std::uint8_t ResponseCode() const noexcept
    {
        return static_cast<std::uint8_t>(flags & 0x000FU);
    }
};

/// @brief Single DNS question section entry.
struct DnsWireQuestion
{
    foundation::StaticString<253U> name{};
    DnsRecordType type{DnsRecordType::A};
    DnsClass rrClass{DnsClass::Internet};
};

/// @brief Single decoded or encoded DNS answer resource record.
struct DnsWireAnswer
{
    foundation::StaticString<253U> name{};
    DnsRecordType type{DnsRecordType::A};
    DnsClass rrClass{DnsClass::Internet};
    std::uint32_t ttlSeconds{0U};
    Ipv4Address ipv4{};
    std::array<std::uint8_t, 16U> ipv6{};
    foundation::StaticString<253U> targetName{};
    std::uint16_t rdataLength{0U};
};

/// @brief Fixed-capacity decoded DNS message container.
struct DnsWireMessage
{
    static constexpr std::size_t kMaxQuestions = 2U;
    static constexpr std::size_t kMaxAnswers = 8U;

    DnsWireHeader header{};
    std::array<DnsWireQuestion, kMaxQuestions> questions{};
    std::uint8_t questionCount{0U};
    std::array<DnsWireAnswer, kMaxAnswers> answers{};
    std::uint8_t answerCount{0U};
};

/// @brief Bounded RFC 1035 DNS wire-format codec with compression-pointer loop guard.
class DnsWireCodec
{
public:
    static constexpr std::size_t kHeaderBytes = 12U;
    static constexpr std::size_t kMaxPacketBytes = 512U;
    static constexpr std::size_t kMaxLabelBytes = 63U;
    static constexpr std::size_t kMaxNameBytes = 253U;
    static constexpr std::uint8_t kMaxPointerJumps = 8U;
    static constexpr std::uint16_t kFlagRecursionDesired = 0x0100U;
    static constexpr std::uint16_t kFlagResponse = 0x8000U;

    [[nodiscard]] static bool IsValidHostname(std::string_view hostname) noexcept
    {
        if (hostname.empty() || hostname.size() > kMaxNameBytes || hostname.front() == '.')
        {
            return false;
        }
        if (hostname.back() == '.')
        {
            hostname.remove_suffix(1U);
        }
        std::size_t labelLen = 0U;
        for (const char ch : hostname)
        {
            if (ch == '.')
            {
                if (labelLen == 0U || labelLen > kMaxLabelBytes)
                {
                    return false;
                }
                labelLen = 0U;
                continue;
            }
            const bool valid = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                               (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
            if (!valid || ++labelLen > kMaxLabelBytes)
            {
                return false;
            }
        }
        return labelLen > 0U && labelLen <= kMaxLabelBytes;
    }

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeQuery(std::uint16_t queryId, std::string_view hostname, DnsRecordType qtype,
                std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeResponse(std::uint16_t queryId, std::uint16_t flags, std::string_view questionName,
                   DnsRecordType qtype, std::span<const DnsWireAnswer> answers,
                   std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    DecodeDomainName(std::span<const std::uint8_t> packet, std::size_t startOffset,
                     foundation::StaticString<kMaxNameBytes>& outName) noexcept;

    [[nodiscard]] static foundation::Expected<DnsWireMessage>
    DecodeMessage(std::span<const std::uint8_t> packet) noexcept;
};

namespace detail
{
inline bool ReadBe16(foundation::BinaryReader& r, std::uint16_t& out) noexcept
{
    const auto hi = r.ReadU8();
    const auto lo = r.ReadU8();
    if (!hi.has_value() || !lo.has_value())
    {
        return false;
    }
    out = static_cast<std::uint16_t>((static_cast<std::uint16_t>(hi.value()) << 8U) | lo.value());
    return true;
}
inline bool ReadBe32(foundation::BinaryReader& r, std::uint32_t& out) noexcept
{
    std::uint16_t hi = 0U;
    std::uint16_t lo = 0U;
    if (!ReadBe16(r, hi) || !ReadBe16(r, lo))
    {
        return false;
    }
    out = (static_cast<std::uint32_t>(hi) << 16U) | lo;
    return true;
}
inline void WriteBe16(foundation::BinaryWriter& w, std::uint16_t v) noexcept
{
    static_cast<void>(w.WriteU8(static_cast<std::uint8_t>((v >> 8U) & 0xFFU)));
    static_cast<void>(w.WriteU8(static_cast<std::uint8_t>(v & 0xFFU)));
}
inline void WriteBe32(foundation::BinaryWriter& w, std::uint32_t v) noexcept
{
    WriteBe16(w, static_cast<std::uint16_t>((v >> 16U) & 0xFFFFU));
    WriteBe16(w, static_cast<std::uint16_t>(v & 0xFFFFU));
}
inline bool IsDnsLabelChar(char ch) noexcept
{
    const bool alnum =
        (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
    return alnum || ch == '-' || ch == '_';
}
} // namespace detail

} // namespace gbx::api::networking
