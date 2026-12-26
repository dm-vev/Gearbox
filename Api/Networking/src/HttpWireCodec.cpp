/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   HttpWireCodec.cpp
 *
 * Bounded RFC 9110/9112 HTTP/1.1 encoder/decoder rejecting bare CR/LF,
 * duplicate Content-Length, and Transfer-Encoding+Content-Length smuggling.
 */

#include "gbx/Api/Networking/HttpWireCodec.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::api::networking
{
namespace
{

void WriteText(foundation::BinaryWriter& writer, std::string_view text) noexcept
{
    static_cast<void>(writer.WriteBytes(std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}));
}

[[nodiscard]] foundation::Expected<std::size_t>
WriteMessageBody(foundation::BinaryWriter& writer, std::span<const HttpWireHeader> headers,
                 std::span<const std::uint8_t> body) noexcept
{
    if (headers.size() > HttpWireCodec::kMaxHeaders)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    if (body.size() > HttpWireCodec::kMaxBodyBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }
    for (const HttpWireHeader& hdr : headers)
    {
        if (!HttpWireCodec::IsValidToken(hdr.name) || !HttpWireCodec::IsValidHeaderValue(hdr.value))
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        WriteText(writer, hdr.name);
        WriteText(writer, ": ");
        WriteText(writer, hdr.value);
        WriteText(writer, "\r\n");
    }
    WriteText(writer, "\r\n");
    static_cast<void>(writer.WriteBytes(body));
    return writer.GetStatus().is_ok() ? foundation::Expected<std::size_t>{writer.BytesWritten()}
                                      : foundation::unexpected(writer.GetStatus());
}

[[nodiscard]] bool ParseContentLength(std::string_view text, std::size_t& outLen) noexcept
{
    if (text.empty())
    {
        return false;
    }
    std::uint64_t acc = 0ULL;
    for (const char ch : text)
    {
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        const auto digit = static_cast<std::uint64_t>(ch - '0');
        if (acc > (0xFFFFFFFFULL - digit) / 10ULL)
        {
            return false;
        }
        acc = (acc * 10ULL) + digit;
    }
    if (acc > HttpWireCodec::kMaxBodyBytes)
    {
        return false;
    }
    outLen = static_cast<std::size_t>(acc);
    return true;
}

[[nodiscard]] foundation::Status ParseHeaderBlock(std::string_view lines,
                                                  std::array<HttpWireHeader, 16U>& outHeaders,
                                                  std::uint8_t& outCount, std::size_t& outLen,
                                                  bool& outHasLen) noexcept
{
    outCount = 0U;
    outLen = 0U;
    outHasLen = false;
    bool hasTe = false;
    for (std::size_t pos = 0U; pos < lines.size();)
    {
        const std::size_t eol = lines.find("\r\n", pos);
        const std::string_view line =
            (eol == std::string_view::npos) ? lines.substr(pos) : lines.substr(pos, eol - pos);
        const std::size_t colon = line.find(':');
        if (line.empty() || colon == std::string_view::npos ||
            outCount >= HttpWireCodec::kMaxHeaders || line.find('\r') != std::string_view::npos ||
            line.find('\n') != std::string_view::npos)
        {
            return foundation::StatusCode::MalformedPayload;
        }
        const std::string_view name = line.substr(0U, colon);
        const std::string_view val = foundation::AsciiText::TrimWhitespace(line.substr(colon + 1U));
        if (!HttpWireCodec::IsValidToken(name) || !HttpWireCodec::IsValidHeaderValue(val))
        {
            return foundation::StatusCode::InvalidArgument;
        }
        hasTe = hasTe || foundation::AsciiText::EqualsIgnoreCase(name, "Transfer-Encoding");
        if (foundation::AsciiText::EqualsIgnoreCase(name, "Content-Length"))
        {
            std::size_t parsed = 0U;
            if (outHasLen || !ParseContentLength(val, parsed))
            {
                return foundation::StatusCode::ProtocolError;
            }
            outHasLen = true;
            outLen = parsed;
        }
        outHeaders[outCount++] = HttpWireHeader{name, val};
        pos = (eol == std::string_view::npos) ? lines.size() : (eol + 2U);
    }
    // Reject combined Transfer-Encoding and Content-Length to block request smuggling.
    return (hasTe && outHasLen) ? foundation::Status{foundation::StatusCode::ProtocolError}
                                : foundation::Status::ok();
}

[[nodiscard]] foundation::Status DecodeEnvelope(std::span<const std::uint8_t> wireBytes,
                                                std::string_view& outStartLine,
                                                std::array<HttpWireHeader, 16U>& outHeaders,
                                                std::uint8_t& outCount,
                                                std::span<const std::uint8_t>& outBody) noexcept
{
    const std::string_view text{reinterpret_cast<const char*>(wireBytes.data()), wireBytes.size()};
    const std::size_t cap = (text.size() > HttpWireCodec::kMaxHeaderBlockBytes)
                                ? HttpWireCodec::kMaxHeaderBlockBytes
                                : text.size();
    const std::size_t headerEnd = text.substr(0U, cap).find("\r\n\r\n");
    if (headerEnd == std::string_view::npos)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    const std::string_view head = text.substr(0U, headerEnd);
    const std::size_t eol = head.find("\r\n");
    outStartLine = (eol == std::string_view::npos) ? head : head.substr(0U, eol);
    if (outStartLine.find('\r') != std::string_view::npos ||
        outStartLine.find('\n') != std::string_view::npos)
    {
        return foundation::StatusCode::MalformedPayload;
    }
    std::size_t contentLen = 0U;
    bool hasContentLen = false;
    if (eol != std::string_view::npos)
    {
        if (const auto st = ParseHeaderBlock(head.substr(eol + 2U), outHeaders, outCount,
                                             contentLen, hasContentLen);
            !st.is_ok())
        {
            return st;
        }
    }
    foundation::BinaryReader reader{wireBytes.subspan(headerEnd + 4U)};
    const std::size_t wanted = hasContentLen ? contentLen : reader.RemainingBytes();
    if (wanted > HttpWireCodec::kMaxBodyBytes)
    {
        return foundation::StatusCode::MessageTooLarge;
    }
    const auto sliced = reader.SliceBytes(wanted);
    if (!sliced.has_value() || (hasContentLen && !reader.IsAtEnd()))
    {
        return foundation::StatusCode::MalformedPayload;
    }
    outBody = sliced.value();
    return foundation::Status::ok();
}

[[nodiscard]] std::string_view LookupHeader(std::span<const HttpWireHeader> headers,
                                            std::string_view name) noexcept
{
    for (const HttpWireHeader& hdr : headers)
    {
        if (foundation::AsciiText::EqualsIgnoreCase(hdr.name, name))
        {
            return hdr.value;
        }
    }
    return {};
}

} // namespace

std::string_view HttpWireRequest::FindHeader(std::string_view name) const noexcept
{
    return LookupHeader(std::span<const HttpWireHeader>{headers.data(), headerCount}, name);
}

std::string_view HttpWireResponse::FindHeader(std::string_view name) const noexcept
{
    return LookupHeader(std::span<const HttpWireHeader>{headers.data(), headerCount}, name);
}

foundation::Expected<std::size_t> HttpWireCodec::EncodeRequest(
    std::string_view method, std::string_view target, std::span<const HttpWireHeader> headers,
    std::span<const std::uint8_t> body, std::span<std::uint8_t> destination) noexcept
{
    if (method.size() > kMaxMethodBytes || !IsValidToken(method) || !IsValidTarget(target))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    foundation::BinaryWriter writer{destination};
    WriteText(writer, method);
    WriteText(writer, " ");
    WriteText(writer, target);
    WriteText(writer, " HTTP/1.1\r\n");
    return WriteMessageBody(writer, headers, body);
}

foundation::Expected<std::size_t>
HttpWireCodec::EncodeResponse(std::uint16_t statusCode, std::string_view reasonPhrase,
                              std::span<const HttpWireHeader> headers,
                              std::span<const std::uint8_t> body,
                              std::span<std::uint8_t> destination) noexcept
{
    if (statusCode < 100U || statusCode > 599U || !IsValidReasonPhrase(reasonPhrase))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::array<char, 3U> digits{static_cast<char>('0' + ((statusCode / 100U) % 10U)),
                                      static_cast<char>('0' + ((statusCode / 10U) % 10U)),
                                      static_cast<char>('0' + (statusCode % 10U))};
    foundation::BinaryWriter writer{destination};
    WriteText(writer, "HTTP/1.1 ");
    WriteText(writer, std::string_view{digits.data(), digits.size()});
    WriteText(writer, " ");
    WriteText(writer, reasonPhrase);
    WriteText(writer, "\r\n");
    return WriteMessageBody(writer, headers, body);
}

foundation::Expected<HttpWireRequest>
HttpWireCodec::DecodeRequest(std::span<const std::uint8_t> wireBytes) noexcept
{
    HttpWireRequest req{};
    std::string_view line{};
    if (const auto st = DecodeEnvelope(wireBytes, line, req.headers, req.headerCount, req.body);
        !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    const std::size_t sp1 = line.find(' ');
    const std::size_t sp2 = (sp1 == std::string_view::npos) ? sp1 : line.find(' ', sp1 + 1U);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    req.method = line.substr(0U, sp1);
    req.target = line.substr(sp1 + 1U, sp2 - sp1 - 1U);
    req.version = line.substr(sp2 + 1U);
    if (req.method.size() > kMaxMethodBytes || !IsValidToken(req.method) ||
        !IsValidTarget(req.target) || !IsValidVersion(req.version))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return req;
}

foundation::Expected<HttpWireResponse>
HttpWireCodec::DecodeResponse(std::span<const std::uint8_t> wireBytes) noexcept
{
    HttpWireResponse resp{};
    std::string_view line{};
    if (const auto st = DecodeEnvelope(wireBytes, line, resp.headers, resp.headerCount, resp.body);
        !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (line.size() < 12U || line[8] != ' ' || (line.size() > 12U && line[12] != ' '))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    resp.version = line.substr(0U, 8U);
    std::uint16_t code = 0U;
    for (std::size_t i = 9U; i < 12U; ++i)
    {
        if (line[i] < '0' || line[i] > '9')
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        code = static_cast<std::uint16_t>((code * 10U) + static_cast<std::uint16_t>(line[i] - '0'));
    }
    resp.statusCode = code;
    resp.reasonPhrase = (line.size() > 12U) ? line.substr(13U) : std::string_view{};
    if (code < 100U || code > 599U || !IsValidVersion(resp.version) ||
        !IsValidReasonPhrase(resp.reasonPhrase))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return resp;
}

} // namespace gbx::api::networking
