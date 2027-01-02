/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   Utf8LineEditor.hpp
 *
 * Zero-heap UTF-8 codepoint-aware single-line editor for hardware keyboard and
 * IME text fields, supporting cursor movement, selection, and secret scrubbing.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); fixed 256-byte buffer.
 *   - Cursor and selection offsets always remain aligned to UTF-8 boundaries.
 *   - ScrubSecret() performs volatile zeroing with a compiler barrier.
 *
 * Concurrency:
 *   - Owned by a single UI thread or input coroutine; not internally locked.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gbx::api::input
{

/// @brief Fixed-capacity UTF-8 single-line text editor with grapheme-safe cursor navigation.
class Utf8LineEditor
{
public:
    static constexpr std::size_t kMaxBytes = 255U;

    Utf8LineEditor() noexcept = default;

    /// @brief Resets text content, caret, and selection to empty.
    void Clear() noexcept;

    /// @brief Deterministically wipes underlying buffer bytes for PIN/password fields.
    void ScrubSecret() noexcept;

    /// @brief Replaces contents with a valid UTF-8 prefix fitting within `kMaxBytes`.
    void SetText(std::string_view utf8Text) noexcept;

    [[nodiscard]] std::string_view Text() const noexcept { return {m_buffer.data(), m_length}; }
    [[nodiscard]] std::size_t Length() const noexcept { return m_length; }
    [[nodiscard]] std::size_t CaretByte() const noexcept { return m_caretByte; }
    [[nodiscard]] std::size_t AnchorByte() const noexcept { return m_anchorByte; }
    [[nodiscard]] bool Empty() const noexcept { return m_length == 0U; }
    [[nodiscard]] bool HasSelection() const noexcept { return m_anchorByte != m_caretByte; }
    [[nodiscard]] std::string_view SelectedText() const noexcept;
    [[nodiscard]] std::size_t CodepointCount() const noexcept;

    bool InsertUtf8(std::string_view utf8Snippet) noexcept;
    bool Backspace() noexcept;
    bool DeleteForward() noexcept;
    bool MoveLeft(bool extendSelection = false) noexcept;
    bool MoveRight(bool extendSelection = false) noexcept;
    bool MoveHome(bool extendSelection = false) noexcept;
    bool MoveEnd(bool extendSelection = false) noexcept;
    bool SetSelection(std::size_t anchor, std::size_t caret) noexcept;
    void SelectAll() noexcept;
    bool DeleteSelection() noexcept;

private:
    [[nodiscard]] std::size_t PrevCodepointBoundary(std::size_t bytePos) const noexcept;
    [[nodiscard]] std::size_t NextCodepointBoundary(std::size_t bytePos) const noexcept;
    void EraseRange(std::size_t startByte, std::size_t endByte) noexcept;

    std::array<char, kMaxBytes + 1U> m_buffer{};
    std::size_t m_length{0U};
    std::size_t m_caretByte{0U};
    std::size_t m_anchorByte{0U};
};

} // namespace gbx::api::input
