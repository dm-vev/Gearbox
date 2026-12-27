/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   KdbxXml.cpp
 *
 * Compact freestanding KeePass XML `<Entry>` serializer/parser and RFC 8439
 * ChaCha20 outer cipher shared by `KdbxCodec.cpp`.
 */

#include <array>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Applications/SecurityVault/KdbxCodec.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::apps::security_vault::kdbx_detail
{
using foundation::BinaryWriter;
using foundation::Status;

namespace
{

[[nodiscard]] constexpr std::uint32_t RotL32(std::uint32_t v, std::uint32_t n) noexcept
{
    return (v << n) | (v >> (32U - n));
}

void QuarterRound(std::uint32_t& a, std::uint32_t& b, std::uint32_t& c, std::uint32_t& d) noexcept
{
    a += b;
    d = RotL32(d ^ a, 16U);
    c += d;
    b = RotL32(b ^ c, 12U);
    a += b;
    d = RotL32(d ^ a, 8U);
    c += d;
    b = RotL32(b ^ c, 7U);
}

[[nodiscard]] bool AppendText(BinaryWriter& w, std::string_view text) noexcept
{
    return text.empty() ||
           w.WriteBytes({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()}).is_ok();
}

struct XmlEntity
{
    std::string_view token;
    char ch;
};

constexpr std::array<XmlEntity, 5U> kXmlEntities{{
    {"&lt;", '<'},
    {"&gt;", '>'},
    {"&amp;", '&'},
    {"&quot;", '"'},
    {"&apos;", '\''},
}};

[[nodiscard]] bool AppendXmlEscaped(BinaryWriter& w, std::string_view text) noexcept
{
    std::size_t runStart = 0U;
    for (std::size_t i = 0U; i < text.size(); ++i)
    {
        for (const auto& e : kXmlEntities)
        {
            if (text[i] == e.ch)
            {
                if ((i > runStart && !AppendText(w, text.substr(runStart, i - runStart))) ||
                    !AppendText(w, e.token))
                {
                    return false;
                }
                runStart = i + 1U;
                break;
            }
        }
    }
    return (runStart >= text.size()) || AppendText(w, text.substr(runStart));
}

[[nodiscard]] bool AppendField(BinaryWriter& w, std::string_view key, std::string_view val) noexcept
{
    return AppendText(w, "<String><Key>") && AppendXmlEscaped(w, key) &&
           AppendText(w, "</Key><Value>") && AppendXmlEscaped(w, val) &&
           AppendText(w, "</Value></String>");
}

[[nodiscard]] bool UnescapeXml(std::string_view raw, std::span<char> out,
                               std::size_t& outLen) noexcept
{
    outLen = 0U;
    for (std::size_t i = 0U; i < raw.size();)
    {
        if (outLen >= out.size())
        {
            return false;
        }
        bool matched = false;
        if (raw[i] == '&')
        {
            const std::string_view tail = raw.substr(i);
            for (const auto& e : kXmlEntities)
            {
                if (tail.starts_with(e.token))
                {
                    out[outLen++] = e.ch;
                    i += e.token.size();
                    matched = true;
                    break;
                }
            }
        }
        if (!matched)
        {
            out[outLen++] = raw[i++];
        }
    }
    return true;
}

[[nodiscard]] bool DecodeXmlField(std::string_view raw, std::span<char> buf,
                                  std::string_view& outView) noexcept
{
    std::size_t len = 0U;
    if (!UnescapeXml(raw, buf, len))
    {
        return false;
    }
    outView = {buf.data(), len};
    return true;
}

[[nodiscard]] std::string_view ExtractTag(std::string_view src, std::string_view open,
                                          std::string_view close) noexcept
{
    const std::size_t a = src.find(open);
    if (a == std::string_view::npos)
    {
        return {};
    }
    const std::size_t start = a + open.size();
    const std::size_t b = src.find(close, start);
    return (b == std::string_view::npos) ? std::string_view{} : src.substr(start, b - start);
}

[[nodiscard]] int HexVal(char c) noexcept
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F')
    {
        return 10 + (c - 'A');
    }
    return (c >= 'a' && c <= 'f') ? (10 + (c - 'a')) : -1;
}

[[nodiscard]] std::size_t DecodeHex(std::string_view hex, std::span<std::uint8_t> dst) noexcept
{
    if ((hex.size() & 1U) != 0U || (hex.size() / 2U) > dst.size())
    {
        return 0U;
    }
    for (std::size_t i = 0U; i < hex.size() / 2U; ++i)
    {
        const int hi = HexVal(hex[i * 2U]);
        const int lo = HexVal(hex[(i * 2U) + 1U]);
        if (hi < 0 || lo < 0)
        {
            return 0U;
        }
        dst[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return hex.size() / 2U;
}

} // namespace

void ApplyChaCha20(std::span<const std::uint8_t, 32U> key, std::span<const std::uint8_t, 12U> nonce,
                   std::span<const std::uint8_t> in, std::span<std::uint8_t> out) noexcept
{
    std::array<std::uint32_t, 16U> state{};
    std::array<std::uint32_t, 16U> work{};
    std::array<std::uint8_t, 64U> stream{};
    api::security::ScopedMemoryZeroizer stateGuard{
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(state.data()), sizeof(state)}};
    api::security::ScopedMemoryZeroizer workGuard{
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(work.data()), sizeof(work)}};
    api::security::ScopedMemoryZeroizer guard{std::span<std::uint8_t>{stream}};
    state[0] = 0x61707865U;
    state[1] = 0x3320646EU;
    state[2] = 0x79622D32U;
    state[3] = 0x6B206574U;
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        state[4U + i] = foundation::read_little_endian_u32(key.data() + (i * 4U));
    }
    for (std::size_t i = 0U; i < 3U; ++i)
    {
        state[13U + i] = foundation::read_little_endian_u32(nonce.data() + (i * 4U));
    }
    for (std::size_t off = 0U; off < in.size(); off += 64U)
    {
        work = state;
        for (int r = 0; r < 10; ++r)
        {
            QuarterRound(work[0], work[4], work[8], work[12]);
            QuarterRound(work[1], work[5], work[9], work[13]);
            QuarterRound(work[2], work[6], work[10], work[14]);
            QuarterRound(work[3], work[7], work[11], work[15]);
            QuarterRound(work[0], work[5], work[10], work[15]);
            QuarterRound(work[1], work[6], work[11], work[12]);
            QuarterRound(work[2], work[7], work[8], work[13]);
            QuarterRound(work[3], work[4], work[9], work[14]);
        }
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            foundation::write_little_endian_u32(stream.data() + (i * 4U), work[i] + state[i]);
        }
        const std::size_t chunk = (in.size() - off < 64U) ? (in.size() - off) : 64U;
        for (std::size_t i = 0U; i < chunk; ++i)
        {
            out[off + i] = static_cast<std::uint8_t>(in[off + i] ^ stream[i]);
        }
        ++state[12];
    }
}

Status SerializeVaultXml(const TotpVaultModel& vault, std::uint64_t nowMs,
                         std::span<std::uint8_t> outXml, std::size_t& outLen) noexcept
{
    BinaryWriter w{outXml};
    bool ok = AppendText(w, "<KeePassFile><Root><Group>");
    auto& mutableVault = const_cast<TotpVaultModel&>(vault);
    for (std::size_t i = 0U; ok && i < TotpVaultModel::kMaxEntries; ++i)
    {
        CredentialRecord rec{};
        if (!mutableVault.ReadEntry(i, rec, nowMs).is_ok())
        {
            continue;
        }
        ok = AppendText(w, "<Entry>") && AppendField(w, "Title", rec.label.view()) &&
             AppendField(w, "UserName", rec.username.view()) &&
             AppendField(w, "Password", rec.secret.view());
        if (ok && rec.hasTotp)
        {
            std::array<char, 64U> hexBuf{};
            static constexpr char kHex[] = "0123456789ABCDEF";
            for (std::size_t k = 0U; k < rec.totpSecretLen; ++k)
            {
                hexBuf[k * 2U] = kHex[(rec.totpSecret[k] >> 4U) & 0x0FU];
                hexBuf[(k * 2U) + 1U] = kHex[rec.totpSecret[k] & 0x0FU];
            }
            ok = AppendField(w, "otp_hex", {hexBuf.data(), rec.totpSecretLen * 2U});
        }
        ok = ok && AppendText(w, "</Entry>");
        rec.Clear();
    }
    ok = ok && AppendText(w, "</Group></Root></KeePassFile>");
    outLen = ok ? w.BytesWritten() : 0U;
    return ok ? Status::ok() : w.GetStatus();
}

void ImportVaultXmlEntries(std::string_view cursor, TotpVaultModel& destVault, std::uint64_t nowMs,
                           KdbxImportReport& report) noexcept
{
    while (true)
    {
        const std::size_t eStart = cursor.find("<Entry>");
        if (eStart == std::string_view::npos)
        {
            break;
        }
        const std::size_t eEnd = cursor.find("</Entry>", eStart);
        if (eEnd == std::string_view::npos)
        {
            break;
        }
        const std::string_view entry = cursor.substr(eStart + 7U, eEnd - eStart - 7U);
        cursor.remove_prefix(eEnd + 8U);
        CredentialInput in{};
        std::array<char, CredentialRecord::kMaxLabelBytes> labelBuf{};
        std::array<char, CredentialRecord::kMaxUsernameBytes> userBuf{};
        std::array<char, CredentialRecord::kMaxSecretBytes> secretBuf{};
        std::array<std::uint8_t, CredentialRecord::kMaxTotpSecretBytes> totpBytes{};
        api::security::ScopedMemoryZeroizer secretGuard{std::span<std::uint8_t>{
            reinterpret_cast<std::uint8_t*>(secretBuf.data()), sizeof(secretBuf)}};
        api::security::ScopedMemoryZeroizer totpGuard{std::span<std::uint8_t>{totpBytes}};
        bool valid = true;
        std::size_t sPos = 0U;
        while ((sPos = entry.find("<String>", sPos)) != std::string_view::npos)
        {
            const std::size_t sEnd = entry.find("</String>", sPos);
            if (sEnd == std::string_view::npos)
            {
                break;
            }
            const std::string_view kv = entry.substr(sPos, sEnd - sPos);
            const std::string_view k = ExtractTag(kv, "<Key>", "</Key>");
            const std::string_view v = ExtractTag(kv, "<Value>", "</Value>");
            if (k == "Title")
            {
                valid = DecodeXmlField(v, labelBuf, in.label) && valid;
            }
            else if (k == "UserName")
            {
                valid = DecodeXmlField(v, userBuf, in.username) && valid;
            }
            else if (k == "Password")
            {
                valid = DecodeXmlField(v, secretBuf, in.secret) && valid;
            }
            else if (k == "otp_hex")
            {
                in.totpSecret = {totpBytes.data(), DecodeHex(v, totpBytes)};
            }
            sPos = sEnd + 9U;
        }
        if (valid && destVault.AddEntry(in, nowMs).has_value())
        {
            ++report.entriesImported;
            report.totpEntriesImported += in.totpSecret.empty() ? 0U : 1U;
        }
        else
        {
            ++report.entriesSkipped;
        }
    }
}

} // namespace gbx::apps::security_vault::kdbx_detail
