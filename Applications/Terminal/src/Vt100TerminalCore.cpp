/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   Vt100TerminalCore.cpp
 *
 * SSH target parser, UTF-8/VT100 CSI stream state machine, line re-encoder,
 * and sparse CRC-32 checkpoint save/restore for `Vt100TerminalCore`.
 */

#include "gbx/Applications/Terminal/Vt100TerminalCore.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::apps::terminal
{
namespace
{
constexpr std::size_t kHdrBytes = foundation::CheckpointHeader::kEncodedBytes;
using foundation::Status;
using foundation::StatusCode;

[[nodiscard]] bool ParsePort(std::string_view tok, std::uint16_t& out) noexcept
{
    if (tok.empty() || tok.size() > 5U)
    {
        return false;
    }
    std::uint32_t acc = 0U;
    for (const char ch : tok)
    {
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        acc = acc * 10U + static_cast<std::uint32_t>(ch - '0');
    }
    if (acc == 0U || acc > 65535U)
    {
        return false;
    }
    out = static_cast<std::uint16_t>(acc);
    return true;
}

[[nodiscard]] bool ParseSgr(std::string_view tok, std::uint32_t& out) noexcept
{
    out = 0U;
    for (const char ch : tok)
    {
        if (ch < '0' || ch > '9' || out > 10000U)
        {
            return false;
        }
        out = out * 10U + static_cast<std::uint32_t>(ch - '0');
    }
    return true;
}
} // namespace

foundation::Expected<SshTarget> Vt100TerminalCore::ParseSshTarget(std::string_view raw) noexcept
{
    std::string_view sv = foundation::AsciiText::TrimWhitespace(raw);
    if (sv.starts_with("ssh://"))
    {
        sv.remove_prefix(6U);
    }
    while (!sv.empty() && sv.back() == '/')
    {
        sv.remove_suffix(1U);
    }
    SshTarget target{};
    (void)target.user.assign("gbx");
    if (const auto at = sv.find('@'); at != std::string_view::npos)
    {
        if (at == 0U || !target.user.assign(sv.substr(0U, at)))
        {
            return foundation::unexpected(Status{StatusCode::InvalidArgument});
        }
        sv.remove_prefix(at + 1U);
    }
    std::string_view host = sv;
    if (!sv.empty() && sv.front() == '[')
    {
        const auto rb = sv.find(']');
        if (rb == std::string_view::npos || rb <= 1U)
        {
            return foundation::unexpected(Status{StatusCode::InvalidArgument});
        }
        const bool badPort = (rb + 1U) < sv.size() &&
                             (sv[rb + 1U] != ':' || !ParsePort(sv.substr(rb + 2U), target.port));
        if (badPort)
        {
            return foundation::unexpected(Status{StatusCode::InvalidArgument});
        }
        host = sv.substr(0U, rb + 1U);
    }
    else if (const auto col = sv.rfind(':'); col != std::string_view::npos)
    {
        host = sv.substr(0U, col);
        if (!ParsePort(sv.substr(col + 1U), target.port))
        {
            return foundation::unexpected(Status{StatusCode::InvalidArgument});
        }
    }
    if (host.empty() || host.find(' ') != std::string_view::npos || !target.host.assign(host))
    {
        return foundation::unexpected(Status{StatusCode::InvalidArgument});
    }
    return target;
}

void Vt100TerminalCore::WriteUtf8(std::string_view text) noexcept
{
    for (std::size_t pos = 0U; pos < text.size();)
    {
        const char ch = text[pos];
        if (m_escapeState == EscapeState::SawEsc)
        {
            ++pos;
            m_escapeState = (ch == '[') ? EscapeState::InCsi : EscapeState::Ground;
            m_csiLength = 0U;
        }
        else if (m_escapeState == EscapeState::InCsi)
        {
            ++pos;
            if (ch >= 0x40 && ch <= 0x7E)
            {
                ApplyCsi(ch, std::string_view{m_csiBuffer.data(), m_csiLength});
                m_escapeState = EscapeState::Ground;
                m_csiLength = 0U;
            }
            else if (m_csiLength < m_csiBuffer.size())
            {
                m_csiBuffer[m_csiLength++] = ch;
            }
        }
        else if (ch == '\x1b')
        {
            m_escapeState = EscapeState::SawEsc;
            ++pos;
        }
        else if (ch == '\r' || ch == '\n' || ch == '\b' || ch == '\t')
        {
            HandleControlChar(ch);
            ++pos;
        }
        else
        {
            const auto dec = foundation::utf8::decode_one(text.substr(pos));
            pos += (dec.byte_length == 0U) ? 1U : dec.byte_length;
            if (dec.codepoint < 0x20U)
            {
                continue;
            }
            if (m_cursorCol >= kColumns)
            {
                AdvanceNewline();
            }
            m_ring[m_headRow][m_cursorCol++] =
                TerminalCell{dec.codepoint, m_currentColor, m_currentBold};
        }
    }
    // Snap scrollback viewport to the newest output whenever new bytes arrive.
    m_scrollOffset = 0U;
}

void Vt100TerminalCore::ApplyCsi(char finalByte, std::string_view params) noexcept
{
    if (finalByte == 'J' && params == "2")
    {
        ClearScreen();
        return;
    }
    if (finalByte == 'K')
    {
        for (std::size_t col = m_cursorCol; col < kColumns; ++col)
        {
            m_ring[m_headRow][col] = TerminalCell{};
        }
        return;
    }
    if (finalByte == 'H' || finalByte == 'f')
    {
        m_cursorCol = 0U;
        return;
    }
    if (finalByte != 'm')
    {
        return;
    }
    for (std::size_t cur = 0U; cur <= params.size();)
    {
        const auto semi = params.find(';', cur);
        const auto tok =
            (semi == std::string_view::npos) ? params.substr(cur) : params.substr(cur, semi - cur);
        std::uint32_t code = 0U;
        if (ParseSgr(tok, code))
        {
            ApplySgrCode(code);
        }
        if (semi == std::string_view::npos)
        {
            break;
        }
        cur = semi + 1U;
    }
}

foundation::StaticString<Vt100TerminalCore::kColumns * 4U>
Vt100TerminalCore::ReadLineUtf8(std::size_t back) const noexcept
{
    foundation::StaticString<kColumns * 4U> out{};
    if (back >= m_totalLines || back >= kRows)
    {
        return out;
    }
    const auto& row = m_ring[(m_headRow + kRows - back) % kRows];
    std::size_t end = kColumns;
    while (end > 0U && row[end - 1U].GetGlyph() == U' ')
    {
        --end;
    }
    for (std::size_t c = 0U; c < end; ++c)
    {
        char enc[4]{};
        (void)out.append(
            std::string_view{enc, foundation::utf8::encode_one(row[c].GetGlyph(), enc)});
    }
    return out;
}

foundation::Expected<std::size_t>
Vt100TerminalCore::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    if (destination.size() < kHdrBytes)
    {
        return foundation::unexpected(Status{StatusCode::BufferTooSmall});
    }
    foundation::BinaryWriter w{destination.subspan(kHdrBytes)};
    const std::size_t rows = std::min(m_totalLines, kRows);
    bool ok = w.WriteU8(static_cast<std::uint8_t>(m_activeTab)).is_ok() &&
              w.WriteU32(static_cast<std::uint32_t>(m_totalLines)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_cursorCol)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_scrollOffset)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_currentColor)).is_ok() &&
              w.WriteU8(m_currentBold ? 1U : 0U).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(rows)).is_ok();
    for (std::size_t i = 0U; ok && i < rows; ++i)
    {
        const auto& row = m_ring[(m_headRow + kRows - (rows - 1U - i)) % kRows];
        // Strip trailing blank cells per row to keep checkpoint payloads compact.
        std::size_t used = kColumns;
        while (used > 0U && row[used - 1U].packed == static_cast<std::uint32_t>(U' '))
        {
            --used;
        }
        ok = w.WriteU8(static_cast<std::uint8_t>(used)).is_ok();
        for (std::size_t c = 0U; ok && c < used; ++c)
        {
            ok = w.WriteU32(row[c].packed).is_ok();
        }
    }
    const auto crc =
        ok ? foundation::Crc32::Compute(destination.subspan(kHdrBytes, w.BytesWritten())) : 0U;
    foundation::BinaryWriter h{destination.subspan(0U, kHdrBytes)};
    if (!ok || !h.WriteU32(kCheckpointMagic).is_ok() || !h.WriteU32(kSchemaVersion).is_ok() ||
        !h.WriteU32(static_cast<std::uint32_t>(w.BytesWritten())).is_ok() ||
        !h.WriteU32(crc).is_ok())
    {
        return foundation::unexpected(ok ? h.GetStatus() : w.GetStatus());
    }
    return kHdrBytes + w.BytesWritten();
}

Status Vt100TerminalCore::RestoreCheckpoint(std::span<const std::uint8_t> env) noexcept
{
    const auto pl = foundation::CheckpointEnvelope::Verify(kCheckpointMagic, kSchemaVersion, env);
    if (!pl.has_value())
    {
        return pl.error();
    }
    foundation::BinaryReader r{pl.value()};
    const auto tab = r.ReadU8();
    const auto total = r.ReadU32();
    const auto col = r.ReadU8(), scrl = r.ReadU8(), clr = r.ReadU8(), bld = r.ReadU8();
    const auto rows = r.ReadU8();
    if (!tab || !total || !col || !scrl || !clr || !bld || !rows || *tab > 2U || *total == 0U ||
        *col > kColumns || *clr > 7U || *bld > 1U || *rows == 0U || *rows > kRows || *rows > *total)
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    Vt100TerminalCore cand{};
    cand.m_activeTab = static_cast<TerminalTab>(*tab);
    cand.m_totalLines = *total;
    cand.m_cursorCol = *col;
    cand.m_headRow = (*rows - 1U) % kRows;
    cand.m_currentColor = static_cast<AnsiColor>(*clr);
    cand.m_currentBold = (*bld != 0U);
    cand.m_scrollOffset = std::min<std::size_t>(*scrl, cand.MaxScrollOffset());
    for (std::size_t i = 0U; i < *rows; ++i)
    {
        const auto used = r.ReadU8();
        if (!used || *used > kColumns)
        {
            return Status{StatusCode::CheckpointCorrupt};
        }
        for (std::size_t c = 0U; c < *used; ++c)
        {
            const auto packed = r.ReadU32();
            if (!packed)
            {
                return Status{StatusCode::CheckpointCorrupt};
            }
            cand.m_ring[i][c].packed = *packed;
        }
    }
    if (!r.IsAtEnd())
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    *this = cand;
    return Status::ok();
}
} // namespace gbx::apps::terminal
