/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Operating System Environment (World1)
 * Module: GbxEnvironment (InputMethodService)
 * File:   SystemClipboard.hpp
 *
 * Fixed-SRAM ring-buffer clipboard supporting copy/cut/paste history, sensitive
 * entry TTL auto-expiration, and volatile zero-scrubbing on screen lock.
 *
 * Invariants:
 *   - Zero dynamic allocation (~832 bytes total fixed footprint).
 *   - Sensitive clipboard entries scrub deterministically on TTL expiry or lock.
 *
 * Concurrency:
 *   - Owned by the InputMethodService event loop.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gbx::environment::input_method_service
{

/// @brief Fixed-capacity zero-heap clipboard history ring with TTL secret scrubbing.
class SystemClipboard
{
public:
    static constexpr std::size_t kMaxSlots = 4U;
    static constexpr std::size_t kMaxEntryBytes = 191U;
    static constexpr std::uint64_t kDefaultSensitiveTtlMs = 30000ULL;

    SystemClipboard() noexcept = default;
    ~SystemClipboard() noexcept { ClearAll(); }

    SystemClipboard(const SystemClipboard&) = delete;
    SystemClipboard& operator=(const SystemClipboard&) = delete;

    bool Copy(std::string_view utf8Text, std::uint64_t nowMs, bool sensitive = false,
              std::uint64_t ttlMs = 0ULL) noexcept;
    bool Cut(std::string_view utf8Text, std::uint64_t nowMs, bool sensitive = false,
             std::uint64_t ttlMs = 0ULL) noexcept;

    [[nodiscard]] std::string_view Paste(std::uint64_t nowMs) noexcept;
    [[nodiscard]] std::string_view HistoryAt(std::size_t index, std::uint64_t nowMs) noexcept;
    [[nodiscard]] std::size_t HistoryCount(std::uint64_t nowMs) noexcept;
    [[nodiscard]] bool HasContent(std::uint64_t nowMs) noexcept;
    [[nodiscard]] bool IsLatestSensitive(std::uint64_t nowMs) noexcept;
    [[nodiscard]] std::uint32_t Revision() const noexcept { return m_revision; }

    std::size_t ExpireDue(std::uint64_t nowMs) noexcept;
    void OnScreenLocked() noexcept;
    void ClearAll() noexcept;

private:
    struct EntrySlot
    {
        std::array<char, kMaxEntryBytes + 1U> m_bytes{};
        std::size_t m_length{0U};
        std::uint64_t m_expiresAtMs{0ULL};
        bool m_occupied{false};
        bool m_sensitive{false};
        bool m_hasExpiry{false};
    };

    static void ScrubSlot(EntrySlot& slot) noexcept;
    void CompactSlots() noexcept;

    std::array<EntrySlot, kMaxSlots> m_slots{};
    std::size_t m_count{0U};
    std::uint32_t m_revision{0U};
};

} // namespace gbx::environment::input_method_service
