/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   Vt100TerminalCore.hpp
 *
 * Zero-heap VT100/ANSI monospace terminal cell ring buffer (46x32) with CSI
 * escape parsing, UTF-8 decoding, SSH target parsing, and sealed checkpoints.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::apps::terminal
{

/// Active console session tab displayed by the Terminal application.
enum class TerminalTab : std::uint8_t
{
    LocalShell = 0U,  ///< Local diagnostic/VFS shell.
    SshSession = 1U,  ///< Remote SSH session.
    UartMonitor = 2U, ///< Raw serial/UART monitor.
};

/// 3-bit ANSI foreground color palette index stored inside `TerminalCell`.
enum class AnsiColor : std::uint8_t
{
    DefaultText = 0U,
    Red = 1U,
    Green = 2U,
    Yellow = 3U,
    Blue = 4U,
    Magenta = 5U,
    Cyan = 6U,
    Gray = 7U,
};

/// Parsed `[user@]host[:port]` connection target for the SSH tab.
struct SshTarget
{
    foundation::StaticString<31U> user{}; ///< Optional SSH username.
    foundation::StaticString<95U> host{}; ///< Hostname or IP literal.
    std::uint16_t port{22U};              ///< TCP port (defaults to 22).
};

/// 4-byte packed cell: 21-bit Unicode codepoint, 3-bit ANSI foreground color, 1-bit bold flag.
struct TerminalCell
{
    static constexpr std::uint32_t kGlyphMask = 0x001FFFFFU;
    static constexpr std::uint32_t kColorShift = 21U;
    static constexpr std::uint32_t kColorMask = 0x07U;
    static constexpr std::uint32_t kBoldBit = (1U << 24U);

    std::uint32_t packed{static_cast<std::uint32_t>(U' ')};

    constexpr TerminalCell() noexcept = default;
    constexpr TerminalCell(char32_t codepoint, AnsiColor color, bool bold) noexcept
        : packed((static_cast<std::uint32_t>(codepoint) & kGlyphMask) |
                 ((static_cast<std::uint32_t>(color) & kColorMask) << kColorShift) |
                 (bold ? kBoldBit : 0U))
    {
    }

    [[nodiscard]] constexpr char32_t GetGlyph() const noexcept
    {
        return static_cast<char32_t>(packed & kGlyphMask);
    }
    [[nodiscard]] constexpr AnsiColor GetColor() const noexcept
    {
        return static_cast<AnsiColor>((packed >> kColorShift) & kColorMask);
    }
    [[nodiscard]] constexpr bool IsBold() const noexcept { return (packed & kBoldBit) != 0U; }
};

static_assert(sizeof(TerminalCell) == 4U, "TerminalCell must remain 4 bytes packed");

/// Zero-heap VT100/ANSI monospace terminal cell ring buffer (46x32) with CSI parsing,
/// UTF-8 handling, SSH target parser, tab switch state, and checkpoint persistence.
class Vt100TerminalCore
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x5445524DU; // "TERM"
    static constexpr std::uint32_t kSchemaVersion = 1U;
    static constexpr std::size_t kColumns = 46U;
    static constexpr std::size_t kRows = 32U;

    Vt100TerminalCore() noexcept { ClearScreen(); }

    /// Parses `[user@]host[:port]` into a bounded `SshTarget`.
    [[nodiscard]] static foundation::Expected<SshTarget>
    ParseSshTarget(std::string_view rawTarget) noexcept;

    /// Resets the scrollback ring, cursor, SGR attributes, and escape parser state.
    void ClearScreen() noexcept
    {
        for (auto& row : m_ring)
        {
            row.fill(TerminalCell{});
        }
        m_headRow = m_cursorCol = m_scrollOffset = m_csiLength = 0U;
        m_totalLines = 1U;
        m_softWrap.fill(false);
        m_partialSize = 0;
        m_currentColor = AnsiColor::DefaultText;
        m_currentBold = false;
        m_escapeState = EscapeState::Ground;
    }
    /// Decodes UTF-8 bytes and ANSI/CSI sequences into the cell ring.
    void WriteUtf8(std::string_view text) noexcept;
    [[nodiscard]] std::size_t Columns() const noexcept { return m_columns; }
    [[nodiscard]] std::size_t VisibleRows() const noexcept { return m_visible; }

    // The view supplies PSRAM scratch for reflow. Keep hard newlines, colors and parser state.
    void SetViewport(std::size_t columns, std::size_t rows, Vt100TerminalCore& scratch) noexcept
    {
        if (&scratch == this || !columns || columns > kColumns || !rows || rows > kRows)
            return;
        m_visible = rows;
        if (columns != m_columns)
        {
            scratch = *this;
            const auto count = std::min(m_totalLines, kRows);
            m_columns = columns;
            m_headRow = m_cursorCol = m_scrollOffset = 0U;
            m_totalLines = 1U;
            m_ring[0].fill(TerminalCell{});
            m_softWrap.fill(false);
            for (std::size_t back = count; back > 0; --back)
            {
                const auto idx = (scratch.m_headRow + kRows + 1U - back) % kRows;
                if (back < count && !scratch.m_softWrap[idx])
                    AdvanceNewline();
                const auto& row = scratch.m_ring[idx];
                auto end = scratch.m_columns;
                if (back == 1U || !scratch.m_softWrap[(idx + 1U) % kRows])
                {
                    while (end && row[end - 1U].GetGlyph() == U' ')
                        --end;
                }
                if (back == 1U)
                    end = std::max(end, scratch.m_cursorCol);
                for (std::size_t col = 0; col < end; ++col)
                {
                    if (m_cursorCol >= m_columns)
                        AdvanceNewline(true);
                    m_ring[m_headRow][m_cursorCol++] = row[col];
                }
            }
            m_scrollOffset = scratch.m_scrollOffset;
        }
        m_scrollOffset = std::min(m_scrollOffset, MaxScrollOffset());
    }
    /// Shifts the viewport scroll offset (positive scrolls upward into history).
    void ScrollBy(std::int32_t deltaUp) noexcept
    {
        const std::int64_t next = static_cast<std::int64_t>(m_scrollOffset) + deltaUp;
        m_scrollOffset = static_cast<std::size_t>(
            std::clamp(next, std::int64_t{0}, static_cast<std::int64_t>(MaxScrollOffset())));
    }
    void SetActiveTab(TerminalTab tab) noexcept { m_activeTab = tab; }

    [[nodiscard]] TerminalTab GetActiveTab() const noexcept { return m_activeTab; }
    [[nodiscard]] std::size_t GetScrollOffset() const noexcept { return m_scrollOffset; }
    [[nodiscard]] std::size_t GetCursorColumn() const noexcept { return m_cursorCol; }
    [[nodiscard]] std::size_t GetTotalLines() const noexcept { return m_totalLines; }
    [[nodiscard]] AnsiColor GetCurrentColor() const noexcept { return m_currentColor; }
    [[nodiscard]] bool IsCurrentBold() const noexcept { return m_currentBold; }

    /// Re-encodes row `back` (0 = newest row) into a UTF-8 string without trailing spaces.
    [[nodiscard]] foundation::StaticString<kColumns * 4U>
    ReadLineUtf8(std::size_t back = 0U) const noexcept;
    /// Returns the packed cell at `(back, col)` or `OutOfRange`.
    [[nodiscard]] foundation::Expected<TerminalCell> GetCell(std::size_t back,
                                                             std::size_t col) const noexcept
    {
        return (back < m_totalLines && back < kRows && col < kColumns)
                   ? foundation::Expected<TerminalCell>{m_ring[(m_headRow + kRows - back) % kRows]
                                                              [col]}
                   : foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }

    /// Serializes terminal screen buffer and metadata into a sealed checkpoint.
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Validates and restores terminal screen buffer and metadata from a checkpoint.
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

private:
    enum class EscapeState : std::uint8_t
    {
        Ground = 0U,
        SawEsc = 1U,
        InCsi = 2U,
    };

    void PutGlyph(char32_t glyph) noexcept
    {
        if (m_cursorCol >= m_columns)
            AdvanceNewline(true);
        m_ring[m_headRow][m_cursorCol++] = TerminalCell{glyph, m_currentColor, m_currentBold};
    }

    void FeedByte(char ch) noexcept
    {
        m_partial[m_partialSize++] = ch;
        const auto lead = static_cast<std::uint8_t>(m_partial[0]);
        const unsigned length = lead >= 0xF0U ? 4U : lead >= 0xE0U ? 3U : lead >= 0xC2U ? 2U : 1U;
        if (m_partialSize < length && lead <= 0xF4U)
            return;
        const auto scalar = foundation::utf8::decode_one({m_partial.data(), m_partialSize});
        m_partialSize = 0;
        if (scalar.codepoint >= 0x20U)
            PutGlyph(scalar.codepoint);
    }

    void AdvanceNewline(bool wrapped = false) noexcept
    {
        m_cursorCol = 0U;
        m_headRow = (m_headRow + 1U) % kRows;
        m_ring[m_headRow].fill(TerminalCell{});
        m_softWrap[m_headRow] = wrapped;
        ++m_totalLines;
        if (m_scrollOffset)
            m_scrollOffset = std::min(m_scrollOffset + 1U, MaxScrollOffset());
    }
    void HandleControlChar(char ch) noexcept
    {
        if (ch == '\r')
        {
            m_cursorCol = 0U;
        }
        else if (ch == '\n')
        {
            AdvanceNewline();
        }
        else if (ch == '\b' && m_cursorCol > 0U)
        {
            m_ring[m_headRow][--m_cursorCol] = TerminalCell{U' ', m_currentColor, false};
        }
        else if (ch == '\t')
        {
            const std::size_t stop = ((m_cursorCol / 4U) + 1U) * 4U;
            while (m_cursorCol < stop && m_cursorCol < m_columns)
            {
                m_ring[m_headRow][m_cursorCol++] = TerminalCell{U' ', m_currentColor, false};
            }
            if (m_cursorCol >= m_columns)
            {
                AdvanceNewline();
            }
        }
    }
    void ApplyCsi(char finalByte, std::string_view params) noexcept;
    void ApplySgrCode(std::uint32_t code) noexcept
    {
        if (code == 0U)
        {
            m_currentColor = AnsiColor::DefaultText;
            m_currentBold = false;
        }
        else if (code == 1U || code == 22U)
        {
            m_currentBold = (code == 1U);
        }
        else if (code == 39U)
        {
            m_currentColor = AnsiColor::DefaultText;
        }
        else if ((code >= 30U && code <= 37U) || (code >= 90U && code <= 97U))
        {
            const std::uint32_t idx = (code >= 90U) ? (code - 90U) : (code - 30U);
            m_currentColor = (idx == 0U) ? AnsiColor::Gray : static_cast<AnsiColor>(idx);
        }
    }
    [[nodiscard]] std::size_t MaxScrollOffset() const noexcept
    {
        const std::size_t usable = std::min(m_totalLines, kRows);
        return usable > m_visible ? usable - m_visible : 0U;
    }

    std::array<std::array<TerminalCell, kColumns>, kRows> m_ring{};
    std::array<bool, kRows> m_softWrap{};
    std::array<char, 4> m_partial{};
    std::size_t m_partialSize{};
    std::size_t m_columns{kColumns}, m_visible{1U};
    std::array<char, 24U> m_csiBuffer{};
    std::size_t m_csiLength{0U};
    std::size_t m_headRow{0U};
    std::size_t m_totalLines{1U};
    std::size_t m_cursorCol{0U};
    std::size_t m_scrollOffset{0U};
    AnsiColor m_currentColor{AnsiColor::DefaultText};
    bool m_currentBold{false};
    EscapeState m_escapeState{EscapeState::Ground};
    TerminalTab m_activeTab{TerminalTab::LocalShell};
};

} // namespace gbx::apps::terminal
