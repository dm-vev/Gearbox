/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: Emulators
 * File:   ZMachinePagedStory.hpp
 *
 * Caller/PSRAM-arena paged story-file reader supporting Z-Machine v3 and v5
 * interactive-fiction files up to 256 KiB without static `.bss` bloat.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - ZERO static `.bss`/`.data` story buffers (`#17.4` DRAM safety).
 *
 * Concurrency:
 *   - Single-threaded Core 1 VM loop.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::emulators
{

/// @brief Larger Z-Machine v3/v5 story reader operating on a caller-supplied PSRAM span.
class ZMachinePagedStory
{
public:
    static constexpr std::size_t kHeaderBytes = 64U;
    static constexpr std::size_t kMaxStoryBytes = 256U * 1024U;

    [[nodiscard]] foundation::Status Mount(std::span<const std::uint8_t> storyBytes) noexcept
    {
        if (storyBytes.size() < kHeaderBytes || storyBytes.size() > kMaxStoryBytes)
        {
            return foundation::Status{foundation::StatusCode::OutOfRange};
        }
        const std::uint8_t ver = storyBytes[0];
        if (ver != 3U && ver != 5U)
        {
            return foundation::Status{foundation::StatusCode::NotSupported};
        }
        m_story = storyBytes;
        m_version = ver;
        m_initPc = ReadU16(0x06U);
        m_storyCrc32 = foundation::Crc32::Compute(storyBytes);
        return (m_initPc < storyBytes.size())
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::MalformedPayload};
    }

    [[nodiscard]] std::uint8_t ReadU8(std::uint32_t addr) const noexcept
    {
        return (addr < m_story.size()) ? m_story[addr] : 0U;
    }

    [[nodiscard]] std::uint16_t ReadU16(std::uint32_t addr) const noexcept
    {
        return static_cast<std::uint16_t>((static_cast<std::uint16_t>(ReadU8(addr)) << 8U) |
                                          ReadU8(addr + 1U));
    }

    [[nodiscard]] std::uint32_t UnpackRoutineAddr(std::uint16_t packed) const noexcept
    {
        const std::uint32_t scale = (m_version <= 3U) ? 2U : 4U;
        return static_cast<std::uint32_t>(packed) * scale;
    }

    [[nodiscard]] std::uint8_t Version() const noexcept { return m_version; }
    [[nodiscard]] std::uint16_t InitialPc() const noexcept { return m_initPc; }
    [[nodiscard]] std::size_t SizeBytes() const noexcept { return m_story.size(); }
    [[nodiscard]] std::uint32_t StoryCrc32() const noexcept { return m_storyCrc32; }

private:
    std::span<const std::uint8_t> m_story{};
    std::uint32_t m_storyCrc32{0U};
    std::uint16_t m_initPc{0U};
    std::uint8_t m_version{0U};
};

} // namespace gbx::apps::emulators
