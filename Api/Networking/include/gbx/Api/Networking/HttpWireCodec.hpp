/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   HttpWireCodec.hpp
 *
 * Bounded RFC 9110/9112 HTTP/1.1 wire codec with strict token, header value,
 * target, and CRLF-injection validation. Zero heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::networking
{

/// @brief Borrowed view of a single HTTP header name/value pair.
struct HttpWireHeader
{
    std::string_view name{};
    std::string_view value{};
};

/// @brief Zero-copy decoded HTTP/1.x request view borrowing the caller's wire buffer.
struct HttpWireRequest
{
    static constexpr std::size_t kMaxHeaders = 16U;

    std::string_view method{};
    std::string_view target{};
    std::string_view version{"HTTP/1.1"};
    std::array<HttpWireHeader, kMaxHeaders> headers{};
    std::uint8_t headerCount{0U};
    std::span<const std::uint8_t> body{};

    [[nodiscard]] std::string_view FindHeader(std::string_view name) const noexcept;
};

/// @brief Zero-copy decoded HTTP/1.x response view borrowing the caller's wire buffer.
struct HttpWireResponse
{
    static constexpr std::size_t kMaxHeaders = 16U;

    std::string_view version{"HTTP/1.1"};
    std::uint16_t statusCode{200U};
    std::string_view reasonPhrase{"OK"};
    std::array<HttpWireHeader, kMaxHeaders> headers{};
    std::uint8_t headerCount{0U};
    std::span<const std::uint8_t> body{};

    [[nodiscard]] std::string_view FindHeader(std::string_view name) const noexcept;
};

/// @brief Bounded RFC 9110 / RFC 9112 HTTP/1.1 wire codec with strict CRLF-injection rejection.
class HttpWireCodec
{
public:
    static constexpr std::size_t kMaxHeaders = 16U;
    static constexpr std::size_t kMaxHeaderBlockBytes = 4096U;
    static constexpr std::size_t kMaxBodyBytes = 16384U;
    static constexpr std::size_t kMaxMethodBytes = 16U;
    static constexpr std::size_t kMaxTargetBytes = 512U;
    static constexpr std::size_t kMaxReasonBytes = 64U;

    [[nodiscard]] static bool IsValidToken(std::string_view text) noexcept
    {
        constexpr std::string_view kExtra = "!#$%&'*+-.^_`|~";
        if (text.empty() || text.size() > 63U)
        {
            return false;
        }
        for (const char ch : text)
        {
            const bool alnum =
                (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
            if (!alnum && kExtra.find(ch) == std::string_view::npos)
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static bool IsValidHeaderValue(std::string_view text) noexcept
    {
        for (const char ch : text)
        {
            const auto byte = static_cast<std::uint8_t>(ch);
            if ((byte < 0x20U && ch != '\t') || byte == 0x7FU)
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static bool IsValidTarget(std::string_view text) noexcept
    {
        if (text.empty() || text.size() > kMaxTargetBytes || (text[0] != '/' && text != "*"))
        {
            return false;
        }
        for (const char ch : text)
        {
            const auto byte = static_cast<std::uint8_t>(ch);
            if (byte <= 0x20U || byte == 0x7FU)
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] static bool IsValidReasonPhrase(std::string_view text) noexcept
    {
        return text.size() <= kMaxReasonBytes && IsValidHeaderValue(text);
    }

    [[nodiscard]] static bool IsValidVersion(std::string_view text) noexcept
    {
        return text == "HTTP/1.1" || text == "HTTP/1.0";
    }

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeRequest(std::string_view method, std::string_view target,
                  std::span<const HttpWireHeader> headers, std::span<const std::uint8_t> body,
                  std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeResponse(std::uint16_t statusCode, std::string_view reasonPhrase,
                   std::span<const HttpWireHeader> headers, std::span<const std::uint8_t> body,
                   std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<HttpWireRequest>
    DecodeRequest(std::span<const std::uint8_t> wireBytes) noexcept;

    [[nodiscard]] static foundation::Expected<HttpWireResponse>
    DecodeResponse(std::span<const std::uint8_t> wireBytes) noexcept;
};

} // namespace gbx::api::networking
