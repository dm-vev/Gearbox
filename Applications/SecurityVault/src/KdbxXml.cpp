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
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::security_vault::kdbx_detail
{
using foundation::BinaryWriter;
using foundation::Status;

namespace
{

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

bool ReadField(std::string_view key, std::string_view value, CredentialInput& in,
               std::span<char> label, std::span<char> user, std::span<char> secret,
               std::span<std::uint8_t> totp) noexcept
{
    if (key == "Title")
        return DecodeXmlField(value, label, in.label);
    if (key == "UserName")
        return DecodeXmlField(value, user, in.username);
    if (key == "Password")
        return DecodeXmlField(value, secret, in.secret);
    if (key == "otp_hex")
    {
        in.totpSecret = totp.first(DecodeHex(value, totp));
        return !in.totpSecret.empty();
    }
    if (key == "otp_digits")
    {
        in.totpDigits = value == "8" ? 8U : 6U;
        return value == "6" || value == "8";
    }
    if (key == "otp_period")
    {
        std::uint32_t period = 0;
        for (const char c : value)
        {
            if (c < '0' || c > '9')
                return false;
            const auto digit = static_cast<std::uint32_t>(c - '0');
            if (period > (UINT32_MAX - digit) / 10U)
                return false;
            period = period * 10U + digit;
        }
        in.totpPeriodSeconds = period;
        return period != 0U;
    }
    return key != "otp" && key != "TOTP" && key != "TimeOtp-Secret-Base32";
}
} // namespace

Status SerializeVaultXml(const TotpVaultModel& vault, std::uint64_t, std::span<std::uint8_t> outXml,
                         std::size_t& outLen) noexcept
{
    BinaryWriter w{outXml};
    bool ok = AppendText(w, "<KeePassFile><Root><Group>");

    for (std::size_t i = 0U; ok && i < TotpVaultModel::kMaxEntries; ++i)
    {
        CredentialRecord rec{};
        if (auto st = vault.PeekEntry(i, rec); !st.is_ok())
        {
            if (st.code() != foundation::StatusCode::NotFound)
                return st;
            continue;
        }
        ok = AppendText(w, "<Entry>") && AppendField(w, "Title", rec.label.view()) &&
             AppendField(w, "UserName", rec.username.view()) &&
             AppendField(w, "Password", rec.secret.view());
        if (ok && rec.hasTotp)
        {
            std::array<char, 64U> hexBuf{};
            api::security::ScopedMemoryZeroizer guard{std::span<std::uint8_t>{
                reinterpret_cast<std::uint8_t*>(hexBuf.data()), hexBuf.size()}};
            static constexpr char kHex[] = "0123456789ABCDEF";
            for (std::size_t k = 0U; k < rec.totpSecretLen; ++k)
            {
                hexBuf[k * 2U] = kHex[(rec.totpSecret[k] >> 4U) & 0x0FU];
                hexBuf[(k * 2U) + 1U] = kHex[rec.totpSecret[k] & 0x0FU];
            }
            std::array<char, 16U> period{};
            ok = AppendField(w, "otp_hex", {hexBuf.data(), rec.totpSecretLen * 2U}) &&
                 AppendField(
                     w, "otp_period",
                     foundation::BufferWriter{period}.write_u64(rec.totpPeriodSeconds).view()) &&
                 AppendField(w, "otp_digits", rec.totpDigits == 8U ? "8" : "6");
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
            ++report.entriesSkipped;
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
                valid = false;
                break;
            }
            const std::string_view kv = entry.substr(sPos, sEnd - sPos);
            const std::string_view k = ExtractTag(kv, "<Key>", "</Key>");
            const std::string_view v = ExtractTag(kv, "<Value>", "</Value>");
            valid = valid && kv.find("<Value>") != std::string_view::npos &&
                    kv.find("</Value>") != std::string_view::npos &&
                    ReadField(k, v, in, labelBuf, userBuf, secretBuf, totpBytes);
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
