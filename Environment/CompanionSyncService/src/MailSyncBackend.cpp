/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   MailSyncBackend.cpp
 *
 * Multi-account IMAP/SMTP sync codec, HTML-to-plain-text sanitizer, and offline outbox queuing.
 */

#include "gbx/Environment/CompanionSyncService/TelegramMailBackends.hpp"

#include <cstring>

#include "gbx/Api/Companion/CborMiniCodec.hpp"
#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::environment::companion_sync_service
{
namespace fnd = foundation;
using api::companion::CborWriter;

namespace
{

[[nodiscard]] bool AppendStr(std::span<char> dst, std::size_t& off, std::string_view text) noexcept
{
    if (text.size() > (dst.size() - off))
    {
        return false;
    }
    if (!text.empty())
    {
        std::memcpy(dst.data() + off, text.data(), text.size());
        off += text.size();
    }
    return true;
}

[[nodiscard]] bool AppendU32(std::span<char> dst, std::size_t& off, std::uint32_t val) noexcept
{
    fnd::StaticString<16U> tmp{};
    return tmp.append_unsigned(val) && AppendStr(dst, off, tmp.view());
}

[[nodiscard]] bool StartsWithCi(std::string_view text, std::string_view prefix) noexcept
{
    return text.size() >= prefix.size() &&
           fnd::AsciiText::EqualsIgnoreCase(text.substr(0U, prefix.size()), prefix);
}

[[nodiscard]] char DecodeHtmlEntity(std::string_view entity) noexcept
{
    if (entity == "amp")
    {
        return '&';
    }
    if (entity == "lt")
    {
        return '<';
    }
    if (entity == "gt")
    {
        return '>';
    }
    if (entity == "quot")
    {
        return '"';
    }
    if (entity == "#39" || entity == "apos")
    {
        return '\'';
    }
    if (entity == "nbsp")
    {
        return ' ';
    }
    return '?';
}

} // namespace

fnd::Status MailSyncBackend::AddAccount(const MailAccountConfig& account) noexcept
{
    if (account.accountId == 0U || account.address.empty())
    {
        return fnd::StatusCode::InvalidArgument;
    }
    for (auto& slot : m_accounts)
    {
        if (slot.active && slot.accountId == account.accountId)
        {
            slot = account;
            slot.active = true;
            return fnd::StatusCode::Ok;
        }
    }
    for (auto& slot : m_accounts)
    {
        if (!slot.active)
        {
            slot = account;
            slot.active = true;
            ++m_accountCount;
            return fnd::StatusCode::Ok;
        }
    }
    return fnd::StatusCode::QuotaExceeded;
}

const MailAccountConfig* MailSyncBackend::FindAccount(std::uint32_t accountId) const noexcept
{
    for (const auto& slot : m_accounts)
    {
        if (slot.active && slot.accountId == accountId)
        {
            return &slot;
        }
    }
    return nullptr;
}

fnd::Expected<std::size_t>
MailSyncBackend::FormatImapFetchCommand(std::uint32_t tagNum, std::uint32_t startUid,
                                        std::uint32_t endUid, std::span<char> outCommand) noexcept
{
    if (startUid == 0U || (endUid != 0U && endUid < startUid))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    std::size_t off = 0U;
    const bool ok =
        AppendStr(outCommand, off, "A") && AppendU32(outCommand, off, tagNum) &&
        AppendStr(outCommand, off, " UID FETCH ") && AppendU32(outCommand, off, startUid) &&
        AppendStr(outCommand, off, ":") &&
        (endUid == 0U ? AppendStr(outCommand, off, "*") : AppendU32(outCommand, off, endUid)) &&
        AppendStr(outCommand, off, " (FLAGS ENVELOPE BODY.PEEK[TEXT])\r\n");
    return ok ? fnd::Expected<std::size_t>{off}
              : fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
}

fnd::Expected<std::size_t>
MailSyncBackend::FormatSmtpEnvelope(std::string_view fromAddr, std::string_view toAddr,
                                    std::string_view subject, std::string_view bodyText,
                                    std::span<char> outSmtpScript) noexcept
{
    auto hasHeaderCtl = [](std::string_view s) noexcept
    {
        return s.find('\r') != std::string_view::npos || s.find('\n') != std::string_view::npos ||
               s.find('\0') != std::string_view::npos;
    };
    if (fromAddr.empty() || toAddr.empty() || hasHeaderCtl(fromAddr) || hasHeaderCtl(toAddr) ||
        hasHeaderCtl(subject) || bodyText.find('\0') != std::string_view::npos)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    std::size_t off = 0U;
    bool ok =
        AppendStr(outSmtpScript, off, "MAIL FROM:<") && AppendStr(outSmtpScript, off, fromAddr) &&
        AppendStr(outSmtpScript, off, ">\r\nRCPT TO:<") && AppendStr(outSmtpScript, off, toAddr) &&
        AppendStr(outSmtpScript, off, ">\r\nDATA\r\nSubject: ") &&
        AppendStr(outSmtpScript, off, subject) && AppendStr(outSmtpScript, off, "\r\n\r\n");
    bool atLineStart = true;
    for (const char ch : bodyText)
    {
        if (!ok)
        {
            break;
        }
        if (atLineStart && ch == '.')
        {
            ok = AppendStr(outSmtpScript, off, ".");
        }
        if (ok)
        {
            if (off < outSmtpScript.size())
            {
                outSmtpScript[off++] = ch;
            }
            else
            {
                ok = false;
            }
        }
        atLineStart = (ch == '\n' || ch == '\r');
    }
    ok = ok && AppendStr(outSmtpScript, off, "\r\n.\r\n");
    return ok ? fnd::Expected<std::size_t>{off}
              : fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
}

fnd::Expected<std::size_t> MailSyncBackend::HtmlToPlainText(std::string_view html,
                                                            std::span<char> outPlainText) noexcept
{
    std::size_t out = 0U;
    bool skipBlock = false;
    bool lastWasSpace = true;
    for (std::size_t i = 0U; i < html.size();)
    {
        if (html[i] == '<')
        {
            const std::size_t close = html.find('>', i + 1U);
            if (close == std::string_view::npos)
            {
                break;
            }
            const std::string_view tag = html.substr(i + 1U, close - i - 1U);
            if (StartsWithCi(tag, "script") || StartsWithCi(tag, "style"))
            {
                skipBlock = true;
            }
            else if (StartsWithCi(tag, "/script") || StartsWithCi(tag, "/style"))
            {
                skipBlock = false;
            }
            else if (!skipBlock && (StartsWithCi(tag, "br") || StartsWithCi(tag, "/p") ||
                                    StartsWithCi(tag, "/div")))
            {
                if (out < outPlainText.size() && out > 0U && outPlainText[out - 1U] != '\n')
                {
                    outPlainText[out++] = '\n';
                    lastWasSpace = true;
                }
            }
            i = close + 1U;
            continue;
        }
        if (skipBlock)
        {
            ++i;
            continue;
        }
        char ch = html[i++];
        if (ch == '&')
        {
            const std::size_t semi = html.find(';', i);
            if (semi != std::string_view::npos && (semi - i) <= 6U)
            {
                ch = DecodeHtmlEntity(html.substr(i, semi - i));
                i = semi + 1U;
            }
        }
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
        {
            if (!lastWasSpace && out < outPlainText.size())
            {
                outPlainText[out++] = ' ';
                lastWasSpace = true;
            }
            continue;
        }
        if (out >= outPlainText.size())
        {
            return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
        }
        outPlainText[out++] = ch;
        lastWasSpace = false;
    }
    while (out > 0U && (outPlainText[out - 1U] == ' ' || outPlainText[out - 1U] == '\n'))
    {
        --out;
    }
    return out;
}

fnd::Expected<std::uint64_t>
MailSyncBackend::QueueOfflineDraft(OfflineOutboxStore& outbox, std::uint32_t accountId,
                                   std::string_view toAddr, std::string_view subject,
                                   std::string_view snippet, std::uint64_t nowMs,
                                   std::string_view clientId) noexcept
{
    std::array<std::uint8_t, OutboxEntry::kMaxPayloadBytes> cbor{};
    CborWriter w{cbor};
    const bool ok = w.WriteMapHeader(clientId.empty() ? 5U : 6U).is_ok() &&
                    w.WriteText("op").is_ok() && w.WriteText("mail_send").is_ok() &&
                    w.WriteText("account_id").is_ok() && w.WriteUInt(accountId).is_ok() &&
                    w.WriteText("to").is_ok() && w.WriteText(toAddr).is_ok() &&
                    w.WriteText("subject").is_ok() && w.WriteText(subject).is_ok() &&
                    w.WriteText("body").is_ok() && w.WriteText(snippet).is_ok() &&
                    (clientId.empty() ||
                     (w.WriteText("client_msg_id").is_ok() && w.WriteText(clientId).is_ok()));
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    return outbox.Enqueue(OutboxEntryKind::MailDraft, w.WrittenSpan(), nowMs);
}

} // namespace gbx::environment::companion_sync_service
