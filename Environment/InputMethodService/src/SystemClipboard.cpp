/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Operating System Environment (World1)
 * Module: GbxEnvironment (InputMethodService)
 * File:   SystemClipboard.cpp
 *
 * Implementation of fixed-SRAM clipboard ring storage and volatile secret scrubbing.
 */

#include "gbx/Environment/InputMethodService/SystemClipboard.hpp"

#include <atomic>
#include <cstring>

#include "gbx/Foundation/Utf8.hpp"

namespace gbx::environment::input_method_service
{

void SystemClipboard::ScrubSlot(EntrySlot& slot) noexcept
{
    volatile char* dst = slot.m_bytes.data();
    for (std::size_t i = 0U; i < slot.m_bytes.size(); ++i)
    {
        dst[i] = '\0';
    }
    std::atomic_signal_fence(std::memory_order_seq_cst);
    slot.m_length = 0U;
    slot.m_expiresAtMs = 0ULL;
    slot.m_occupied = false;
    slot.m_sensitive = false;
    slot.m_hasExpiry = false;
}

void SystemClipboard::CompactSlots() noexcept
{
    std::size_t writeIdx = 0U;
    for (std::size_t readIdx = 0U; readIdx < m_count; ++readIdx)
    {
        if (m_slots[readIdx].m_occupied)
        {
            if (writeIdx != readIdx)
            {
                m_slots[writeIdx] = m_slots[readIdx];
                ScrubSlot(m_slots[readIdx]);
            }
            ++writeIdx;
        }
    }
    m_count = writeIdx;
}

bool SystemClipboard::Copy(std::string_view utf8Text, std::uint64_t nowMs, bool sensitive,
                           std::uint64_t ttlMs) noexcept
{
    (void)ExpireDue(nowMs);
    if (utf8Text.empty())
    {
        return false;
    }
    const std::size_t safeLen = foundation::utf8::safe_prefix_length(utf8Text, kMaxEntryBytes);
    if (safeLen == 0U)
    {
        return false;
    }
    if (m_count == kMaxSlots)
    {
        ScrubSlot(m_slots[kMaxSlots - 1U]);
        --m_count;
    }
    for (std::size_t i = m_count; i > 0U; --i)
    {
        m_slots[i] = m_slots[i - 1U];
    }
    EntrySlot& head = m_slots[0U];
    ScrubSlot(head);
    std::memcpy(head.m_bytes.data(), utf8Text.data(), safeLen);
    head.m_bytes[safeLen] = '\0';
    head.m_length = safeLen;
    head.m_occupied = true;
    head.m_sensitive = sensitive;
    const std::uint64_t effectiveTtl =
        (ttlMs > 0ULL) ? ttlMs : (sensitive ? kDefaultSensitiveTtlMs : 0ULL);
    if (effectiveTtl > 0ULL)
    {
        head.m_hasExpiry = true;
        head.m_expiresAtMs = nowMs + effectiveTtl;
    }
    ++m_count;
    ++m_revision;
    return true;
}

bool SystemClipboard::Cut(std::string_view utf8Text, std::uint64_t nowMs, bool sensitive,
                          std::uint64_t ttlMs) noexcept
{
    return Copy(utf8Text, nowMs, sensitive, ttlMs);
}

std::string_view SystemClipboard::Paste(std::uint64_t nowMs) noexcept
{
    return HistoryAt(0U, nowMs);
}

std::string_view SystemClipboard::HistoryAt(std::size_t index, std::uint64_t nowMs) noexcept
{
    (void)ExpireDue(nowMs);
    if (index >= m_count || !m_slots[index].m_occupied)
    {
        return {};
    }
    return {m_slots[index].m_bytes.data(), m_slots[index].m_length};
}

std::size_t SystemClipboard::HistoryCount(std::uint64_t nowMs) noexcept
{
    (void)ExpireDue(nowMs);
    return m_count;
}

bool SystemClipboard::HasContent(std::uint64_t nowMs) noexcept
{
    return HistoryCount(nowMs) > 0U;
}

bool SystemClipboard::IsLatestSensitive(std::uint64_t nowMs) noexcept
{
    (void)ExpireDue(nowMs);
    return (m_count > 0U) && m_slots[0U].m_occupied && m_slots[0U].m_sensitive;
}

std::size_t SystemClipboard::ExpireDue(std::uint64_t nowMs) noexcept
{
    std::size_t expired = 0U;
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (m_slots[i].m_occupied && m_slots[i].m_hasExpiry && nowMs >= m_slots[i].m_expiresAtMs)
        {
            ScrubSlot(m_slots[i]);
            ++expired;
        }
    }
    if (expired > 0U)
    {
        CompactSlots();
        ++m_revision;
    }
    return expired;
}

void SystemClipboard::OnScreenLocked() noexcept
{
    bool scrubbed = false;
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (m_slots[i].m_occupied && m_slots[i].m_sensitive)
        {
            ScrubSlot(m_slots[i]);
            scrubbed = true;
        }
    }
    if (scrubbed)
    {
        CompactSlots();
        ++m_revision;
    }
}

void SystemClipboard::ClearAll() noexcept
{
    for (auto& slot : m_slots)
    {
        ScrubSlot(slot);
    }
    m_count = 0U;
    ++m_revision;
}

} // namespace gbx::environment::input_method_service
