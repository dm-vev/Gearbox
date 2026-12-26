/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   DnsWireCodec.cpp
 *
 * Bounded RFC 1035 DNS wire encoder/decoder with compression-pointer jump
 * limits and strict bounds checking. Zero heap allocation.
 */

#include "gbx/Api/Networking/DnsWireCodec.hpp"

#include <cstring>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::api::networking
{
namespace
{

using detail::IsDnsLabelChar;
using detail::ReadBe16;
using detail::ReadBe32;
using detail::WriteBe16;
using detail::WriteBe32;

[[nodiscard]] foundation::Status WriteName(foundation::BinaryWriter& w,
                                           std::string_view host) noexcept
{
    if (!DnsWireCodec::IsValidHostname(host))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (!host.empty() && host.back() == '.')
    {
        host.remove_suffix(1U);
    }
    for (std::size_t pos = 0U; pos < host.size();)
    {
        const std::size_t found = host.find('.', pos);
        const std::size_t dot = (found == std::string_view::npos) ? host.size() : found;
        static_cast<void>(w.WriteU8(static_cast<std::uint8_t>(dot - pos)));
        static_cast<void>(w.WriteBytes(std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(host.data() + pos), dot - pos}));
        pos = (dot < host.size()) ? (dot + 1U) : host.size();
    }
    return w.WriteU8(0U);
}

[[nodiscard]] foundation::Status WriteQuestion(foundation::BinaryWriter& w,
                                               const DnsWireHeader& hdr, std::string_view name,
                                               DnsRecordType qtype) noexcept
{
    WriteBe16(w, hdr.id);
    WriteBe16(w, hdr.flags);
    WriteBe16(w, hdr.questionCount);
    WriteBe16(w, hdr.answerCount);
    WriteBe16(w, hdr.authorityCount);
    WriteBe16(w, hdr.additionalCount);
    if (const auto st = WriteName(w, name); !st.is_ok())
    {
        return st;
    }
    WriteBe16(w, static_cast<std::uint16_t>(qtype));
    WriteBe16(w, static_cast<std::uint16_t>(DnsClass::Internet));
    return w.GetStatus();
}

[[nodiscard]] foundation::Status WriteRdata(foundation::BinaryWriter& w,
                                            const DnsWireAnswer& ans) noexcept
{
    if (ans.type == DnsRecordType::A)
    {
        WriteBe16(w, 4U);
        return w.WriteBytes(ans.ipv4.octets());
    }
    if (ans.type == DnsRecordType::Aaaa)
    {
        WriteBe16(w, 16U);
        return w.WriteBytes(ans.ipv6);
    }
    if (ans.type == DnsRecordType::Cname || ans.type == DnsRecordType::Ns ||
        ans.type == DnsRecordType::Ptr)
    {
        std::array<std::uint8_t, DnsWireCodec::kMaxNameBytes + 2U> tmp{};
        foundation::BinaryWriter nw{tmp};
        const auto st = WriteName(nw, ans.targetName.view());
        if (!st.is_ok())
        {
            return st;
        }
        WriteBe16(w, static_cast<std::uint16_t>(nw.BytesWritten()));
        return w.WriteBytes(nw.WrittenSpan());
    }
    return foundation::StatusCode::NotSupported;
}

[[nodiscard]] foundation::Status DecodeRdata(std::span<const std::uint8_t> pkt, std::size_t off,
                                             DnsWireAnswer& ans) noexcept
{
    if (ans.rdataLength > pkt.size() || off > (pkt.size() - ans.rdataLength))
    {
        return foundation::StatusCode::MalformedPayload;
    }
    if (ans.type == DnsRecordType::A)
    {
        if (ans.rdataLength != 4U)
        {
            return foundation::StatusCode::MalformedPayload;
        }
        ans.ipv4 = Ipv4Address{pkt[off], pkt[off + 1U], pkt[off + 2U], pkt[off + 3U]};
    }
    else if (ans.type == DnsRecordType::Aaaa)
    {
        if (ans.rdataLength != 16U)
        {
            return foundation::StatusCode::MalformedPayload;
        }
        std::memcpy(ans.ipv6.data(), pkt.data() + off, 16U);
    }
    else if (ans.type == DnsRecordType::Cname || ans.type == DnsRecordType::Ns ||
             ans.type == DnsRecordType::Ptr)
    {
        const auto after = DnsWireCodec::DecodeDomainName(pkt, off, ans.targetName);
        if (!after.has_value())
        {
            return after.error();
        }
        return (after.value() == (off + ans.rdataLength))
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    return foundation::Status::ok();
}

} // namespace

foundation::Expected<std::size_t>
DnsWireCodec::EncodeQuery(std::uint16_t queryId, std::string_view hostname, DnsRecordType qtype,
                          std::span<std::uint8_t> destination) noexcept
{
    const std::size_t cap =
        (destination.size() > kMaxPacketBytes) ? kMaxPacketBytes : destination.size();
    foundation::BinaryWriter w{destination.subspan(0U, cap)};
    const DnsWireHeader hdr{queryId, kFlagRecursionDesired, 1U, 0U, 0U, 0U};
    const auto st = WriteQuestion(w, hdr, hostname, qtype);
    return st.is_ok() ? foundation::Expected<std::size_t>{w.BytesWritten()}
                      : foundation::unexpected(st);
}

foundation::Expected<std::size_t> DnsWireCodec::EncodeResponse(
    std::uint16_t queryId, std::uint16_t flags, std::string_view questionName, DnsRecordType qtype,
    std::span<const DnsWireAnswer> answers, std::span<std::uint8_t> destination) noexcept
{
    if (answers.size() > DnsWireMessage::kMaxAnswers)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    const std::size_t cap =
        (destination.size() > kMaxPacketBytes) ? kMaxPacketBytes : destination.size();
    foundation::BinaryWriter w{destination.subspan(0U, cap)};
    const DnsWireHeader hdr{queryId, static_cast<std::uint16_t>(flags | kFlagResponse),
                            1U,      static_cast<std::uint16_t>(answers.size()),
                            0U,      0U};
    if (const auto st = WriteQuestion(w, hdr, questionName, qtype); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    for (const DnsWireAnswer& ans : answers)
    {
        if (const auto st = WriteName(w, ans.name.view()); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
        WriteBe16(w, static_cast<std::uint16_t>(ans.type));
        WriteBe16(w, static_cast<std::uint16_t>(ans.rrClass));
        WriteBe32(w, ans.ttlSeconds);
        if (const auto st = WriteRdata(w, ans); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
    }
    return w.GetStatus().is_ok() ? foundation::Expected<std::size_t>{w.BytesWritten()}
                                 : foundation::unexpected(w.GetStatus());
}

foundation::Expected<std::size_t>
DnsWireCodec::DecodeDomainName(std::span<const std::uint8_t> packet, std::size_t startOffset,
                               foundation::StaticString<kMaxNameBytes>& outName) noexcept
{
    outName.clear();
    std::size_t pos = startOffset;
    std::size_t returnOffset = 0U;
    bool jumped = false;
    std::uint8_t jumps = 0U;
    while (pos < packet.size())
    {
        const std::uint8_t len = packet[pos];
        if (len == 0U)
        {
            return jumped ? returnOffset : (pos + 1U);
        }
        if ((len & 0xC0U) == 0xC0U)
        {
            const std::size_t target =
                ((pos + 1U) < packet.size())
                    ? ((static_cast<std::size_t>(len & 0x3FU) << 8U) | packet[pos + 1U])
                    : packet.size();
            // Require backward jumps past the header to prevent compression loops.
            if (jumps >= kMaxPointerJumps || target >= pos || target < kHeaderBytes ||
                target >= packet.size())
            {
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::ProtocolError});
            }
            if (!jumped)
            {
                returnOffset = pos + 2U;
                jumped = true;
            }
            pos = target;
            ++jumps;
            continue;
        }
        if ((len & 0xC0U) != 0U || len > kMaxLabelBytes || len > (packet.size() - pos - 1U))
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::ProtocolError});
        }
        if (!outName.empty() && !outName.append_char('.'))
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        for (std::uint8_t i = 0U; i < len; ++i)
        {
            const char ch = static_cast<char>(packet[pos + 1U + i]);
            if (!IsDnsLabelChar(ch) || !outName.append_char(ch))
            {
                return foundation::unexpected(
                    foundation::Status{foundation::StatusCode::MalformedPayload});
            }
        }
        pos += static_cast<std::size_t>(len) + 1U;
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
}

foundation::Expected<DnsWireMessage>
DnsWireCodec::DecodeMessage(std::span<const std::uint8_t> packet) noexcept
{
    if (packet.size() < kHeaderBytes || packet.size() > kMaxPacketBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    foundation::BinaryReader r{packet};
    DnsWireMessage msg{};
    DnsWireHeader& h = msg.header;
    if (!ReadBe16(r, h.id) || !ReadBe16(r, h.flags) || !ReadBe16(r, h.questionCount) ||
        !ReadBe16(r, h.answerCount) || !ReadBe16(r, h.authorityCount) ||
        !ReadBe16(r, h.additionalCount))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (h.questionCount > DnsWireMessage::kMaxQuestions ||
        h.answerCount > DnsWireMessage::kMaxAnswers)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    std::size_t off = r.BytesRead();
    for (std::uint16_t i = 0U; i < h.questionCount; ++i)
    {
        const auto next = DecodeDomainName(packet, off, msg.questions[i].name);
        if (!next.has_value())
        {
            return foundation::unexpected(next.error());
        }
        foundation::BinaryReader t{packet.subspan(next.value())};
        std::uint16_t qt = 0U;
        std::uint16_t qc = 0U;
        if (!ReadBe16(t, qt) || !ReadBe16(t, qc))
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        msg.questions[i].type = static_cast<DnsRecordType>(qt);
        msg.questions[i].rrClass = static_cast<DnsClass>(qc);
        off = next.value() + t.BytesRead();
        ++msg.questionCount;
    }
    for (std::uint16_t i = 0U; i < h.answerCount; ++i)
    {
        DnsWireAnswer& ans = msg.answers[i];
        const auto next = DecodeDomainName(packet, off, ans.name);
        if (!next.has_value())
        {
            return foundation::unexpected(next.error());
        }
        foundation::BinaryReader t{packet.subspan(next.value())};
        std::uint16_t rt = 0U;
        std::uint16_t rc = 0U;
        if (!ReadBe16(t, rt) || !ReadBe16(t, rc) || !ReadBe32(t, ans.ttlSeconds) ||
            !ReadBe16(t, ans.rdataLength))
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::MalformedPayload});
        }
        ans.type = static_cast<DnsRecordType>(rt);
        ans.rrClass = static_cast<DnsClass>(rc);
        const std::size_t rdataOff = next.value() + t.BytesRead();
        if (const auto st = DecodeRdata(packet, rdataOff, ans); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
        off = rdataOff + ans.rdataLength;
        ++msg.answerCount;
    }
    return msg;
}

} // namespace gbx::api::networking
