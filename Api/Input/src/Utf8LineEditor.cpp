/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiInput
 * File:   Utf8LineEditor.cpp
 *
 * Implementation of UTF-8 boundary-safe editing, selection, and secret scrubbing.
 */

#include "gbx/Api/Input/Utf8LineEditor.hpp"

#include <atomic>
#include <cstring>

#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::input
{

void Utf8LineEditor::Clear() noexcept
{
    m_buffer[0U] = '\0';
    m_length = 0U;
    m_caretByte = 0U;
    m_anchorByte = 0U;
}

void Utf8LineEditor::ScrubSecret() noexcept
{
    // Volatile writes + signal fence ensure the compiler never elides zeroing sensitive inputs.
    volatile char* dst = m_buffer.data();
    for (std::size_t i = 0U; i < m_buffer.size(); ++i)
    {
        dst[i] = '\0';
    }
    std::atomic_signal_fence(std::memory_order_seq_cst);
    m_length = 0U;
    m_caretByte = 0U;
    m_anchorByte = 0U;
}

void Utf8LineEditor::SetText(std::string_view utf8Text) noexcept
{
    const std::size_t safeLen = foundation::utf8::safe_prefix_length(utf8Text, kMaxBytes);
    if (safeLen > 0U)
    {
        std::memcpy(m_buffer.data(), utf8Text.data(), safeLen);
    }
    m_buffer[safeLen] = '\0';
    m_length = safeLen;
    m_caretByte = safeLen;
    m_anchorByte = safeLen;
}

std::string_view Utf8LineEditor::SelectedText() const noexcept
{
    if (!HasSelection())
    {
        return {};
    }
    const std::size_t lo = (m_anchorByte < m_caretByte) ? m_anchorByte : m_caretByte;
    const std::size_t hi = (m_anchorByte > m_caretByte) ? m_anchorByte : m_caretByte;
    return Text().substr(lo, hi - lo);
}

std::size_t Utf8LineEditor::CodepointCount() const noexcept
{
    return foundation::utf8::count_codepoints(Text());
}

bool Utf8LineEditor::InsertUtf8(std::string_view utf8Snippet) noexcept
{
    if (utf8Snippet.empty())
    {
        return false;
    }
    for (auto remaining = utf8Snippet; !remaining.empty();)
    {
        const auto decoded = foundation::utf8::decode_one(remaining);
        if (!decoded.valid || decoded.codepoint == 0U)
            return false;
        remaining.remove_prefix(decoded.byte_length);
    }
    const std::size_t insertLen = utf8Snippet.size();
    if (insertLen > kMaxBytes - m_length + SelectedText().size())
    {
        return false;
    }
    if (HasSelection())
    {
        (void)DeleteSelection();
    }
    if (m_caretByte < m_length)
    {
        std::memmove(m_buffer.data() + m_caretByte + insertLen, m_buffer.data() + m_caretByte,
                     m_length - m_caretByte);
    }
    std::memcpy(m_buffer.data() + m_caretByte, utf8Snippet.data(), insertLen);
    m_length += insertLen;
    m_buffer[m_length] = '\0';
    m_caretByte += insertLen;
    m_anchorByte = m_caretByte;
    return true;
}

bool Utf8LineEditor::Backspace() noexcept
{
    if (HasSelection())
    {
        return DeleteSelection();
    }
    if (m_caretByte == 0U)
    {
        return false;
    }
    const std::size_t prev = PrevCodepointBoundary(m_caretByte);
    EraseRange(prev, m_caretByte);
    m_caretByte = prev;
    m_anchorByte = m_caretByte;
    return true;
}

bool Utf8LineEditor::DeleteForward() noexcept
{
    if (HasSelection())
    {
        return DeleteSelection();
    }
    if (m_caretByte >= m_length)
    {
        return false;
    }
    const std::size_t next = NextCodepointBoundary(m_caretByte);
    EraseRange(m_caretByte, next);
    m_anchorByte = m_caretByte;
    return true;
}

bool Utf8LineEditor::MoveLeft(bool extendSelection) noexcept
{
    std::size_t next = m_caretByte;
    if (!extendSelection && HasSelection())
    {
        next = (m_anchorByte < m_caretByte) ? m_anchorByte : m_caretByte;
    }
    else
    {
        next = PrevCodepointBoundary(m_caretByte);
    }
    const bool changed = (next != m_caretByte) || (!extendSelection && HasSelection());
    m_caretByte = next;
    if (!extendSelection)
    {
        m_anchorByte = m_caretByte;
    }
    return changed;
}

bool Utf8LineEditor::MoveRight(bool extendSelection) noexcept
{
    std::size_t next = m_caretByte;
    if (!extendSelection && HasSelection())
    {
        next = (m_anchorByte > m_caretByte) ? m_anchorByte : m_caretByte;
    }
    else
    {
        next = NextCodepointBoundary(m_caretByte);
    }
    const bool changed = (next != m_caretByte) || (!extendSelection && HasSelection());
    m_caretByte = next;
    if (!extendSelection)
    {
        m_anchorByte = m_caretByte;
    }
    return changed;
}

bool Utf8LineEditor::MoveHome(bool extendSelection) noexcept
{
    const bool changed = (m_caretByte != 0U) || (!extendSelection && HasSelection());
    m_caretByte = 0U;
    if (!extendSelection)
    {
        m_anchorByte = 0U;
    }
    return changed;
}

bool Utf8LineEditor::MoveEnd(bool extendSelection) noexcept
{
    const bool changed = (m_caretByte != m_length) || (!extendSelection && HasSelection());
    m_caretByte = m_length;
    if (!extendSelection)
    {
        m_anchorByte = m_length;
    }
    return changed;
}

bool Utf8LineEditor::SetSelection(std::size_t anchor, std::size_t caret) noexcept
{
    const auto boundary = [this](std::size_t pos)
    {
        return pos <= m_length &&
               (pos == m_length ||
                !foundation::utf8::is_continuation_byte(static_cast<std::uint8_t>(m_buffer[pos])));
    };
    if (!boundary(anchor) || !boundary(caret))
    {
        return false;
    }
    m_anchorByte = anchor;
    m_caretByte = caret;
    return true;
}

void Utf8LineEditor::SelectAll() noexcept
{
    m_anchorByte = 0U;
    m_caretByte = m_length;
}

bool Utf8LineEditor::DeleteSelection() noexcept
{
    if (!HasSelection())
    {
        return false;
    }
    const std::size_t lo = (m_anchorByte < m_caretByte) ? m_anchorByte : m_caretByte;
    const std::size_t hi = (m_anchorByte > m_caretByte) ? m_anchorByte : m_caretByte;
    EraseRange(lo, hi);
    m_caretByte = lo;
    m_anchorByte = lo;
    return true;
}

std::size_t Utf8LineEditor::PrevCodepointBoundary(std::size_t bytePos) const noexcept
{
    if (bytePos == 0U)
    {
        return 0U;
    }
    std::size_t pos = (bytePos > m_length) ? m_length : bytePos;
    --pos;
    // Skip UTF-8 continuation bytes (10xxxxxx) to land cleanly on the leading byte.
    while (pos > 0U && (static_cast<std::uint8_t>(m_buffer[pos]) & 0xC0U) == 0x80U)
    {
        --pos;
    }
    return pos;
}

std::size_t Utf8LineEditor::NextCodepointBoundary(std::size_t bytePos) const noexcept
{
    if (bytePos >= m_length)
    {
        return m_length;
    }
    const auto dec = foundation::utf8::decode_one(Text().substr(bytePos));
    const std::size_t step = (dec.byte_length == 0U) ? 1U : dec.byte_length;
    return (bytePos + step <= m_length) ? (bytePos + step) : m_length;
}

void Utf8LineEditor::EraseRange(std::size_t startByte, std::size_t endByte) noexcept
{
    if (endByte <= startByte || endByte > m_length)
    {
        return;
    }
    const std::size_t tail = m_length - endByte;
    if (tail > 0U)
    {
        std::memmove(m_buffer.data() + startByte, m_buffer.data() + endByte, tail);
    }
    m_length -= (endByte - startByte);
    m_buffer[m_length] = '\0';
}

} // namespace gbx::api::input
