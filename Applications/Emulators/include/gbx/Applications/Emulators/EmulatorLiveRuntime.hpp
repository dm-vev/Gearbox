/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: Emulators
 * File:   EmulatorLiveRuntime.hpp
 *
 * Live caller/PSRAM-arena ROM loader for `/sd/roms/{gb,gbc,nes,chip8,if}/`,
 * SRAM save persistence to `/sd/saves/<crc>.sav`, and APU PCM output hook for
 * `AudioMixerService`.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - ZERO static `.bss`/`.data` ROM or RAM buffers (`#17.4` DRAM safety).
 *
 * Concurrency:
 *   - Single-threaded Core 1 emulation loop per runtime instance.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/Emulators/GameBoyMbcCartridge.hpp"
#include "gbx/Applications/Emulators/NesBankedCartridge.hpp"
#include "gbx/Applications/Emulators/ZMachinePagedStory.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::emulators
{

/// @brief Supported emulator ROM folders under `/sd/roms/`.
enum class EmulatorSystemKind : std::uint8_t
{
    GameBoy = 0U,
    GameBoyColor = 1U,
    Nes = 2U,
    Chip8 = 3U,
    InteractiveFiction = 4U,
};

/// @brief Discovered ROM/story catalog entry from `/sd/roms/`.
struct RomCatalogEntry
{
    foundation::StaticString<64U> path{};
    foundation::StaticString<40U> filename{};
    std::uint32_t sizeBytes{0U};
    EmulatorSystemKind system{EmulatorSystemKind::GameBoy};
};

/// @brief Portable SD ROM/save storage port (`/sd/roms/*` & `/sd/saves/*`).
class IEmulatorStoragePort
{
public:
    virtual ~IEmulatorStoragePort() noexcept = default;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ListRoms(std::string_view dirPath, std::span<RomCatalogEntry> outRoms) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadBinary(std::string_view path, std::span<std::uint8_t> outBytes) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    WriteBinary(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;
};

/// @brief APU PCM output hook bridging emulator audio synthesis to `AudioMixerService`.
class IEmulatorAudioSink
{
public:
    virtual ~IEmulatorAudioSink() noexcept = default;

    [[nodiscard]] virtual foundation::Status
    SubmitPcmSamples(std::span<const std::int16_t> samples,
                     std::uint32_t sampleRateHz) noexcept = 0;
};

/// @brief Manages `/sd/roms/*` scanning, SRAM persistence (`/sd/saves/`), and APU PCM hooks.
class EmulatorLiveLibrary
{
public:
    static constexpr std::size_t kMaxRoms = 24U;
    static constexpr std::string_view kSavesDir = "/sd/saves";

    explicit EmulatorLiveLibrary(IEmulatorStoragePort& storage,
                                 IEmulatorAudioSink* audio = nullptr) noexcept
        : m_storage(storage)
        , m_audio(audio)
    {
    }

    [[nodiscard]] static constexpr std::string_view RomDirFor(EmulatorSystemKind sys) noexcept
    {
        switch (sys)
        {
        case EmulatorSystemKind::GameBoy:
            return "/sd/roms/gb";
        case EmulatorSystemKind::GameBoyColor:
            return "/sd/roms/gbc";
        case EmulatorSystemKind::Nes:
            return "/sd/roms/nes";
        case EmulatorSystemKind::Chip8:
            return "/sd/roms/chip8";
        case EmulatorSystemKind::InteractiveFiction:
            return "/sd/roms/if";
        }
        return "/sd/roms";
    }

    [[nodiscard]] foundation::Status ScanSystemRoms(EmulatorSystemKind sys) noexcept
    {
        const auto n = m_storage.ListRoms(RomDirFor(sys), m_roms);
        if (!n.has_value())
        {
            return n.error();
        }
        m_romCount = std::min(n.value(), m_roms.size());
        m_cursor = 0U;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Expected<std::size_t>
    LoadRomIntoArena(std::size_t index, std::span<std::uint8_t> arenaSpan) noexcept
    {
        if (index >= m_romCount)
        {
            return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
        }
        return m_storage.ReadBinary(m_roms[index].path.view(), arenaSpan);
    }

    [[nodiscard]] static bool FormatSavePath(std::uint32_t romCrc32, std::string_view ext,
                                             foundation::StaticString<64U>& out) noexcept
    {
        constexpr char kHex[] = "0123456789ABCDEF";
        if (!out.assign(kSavesDir) || !out.append_char('/'))
        {
            return false;
        }
        for (int shift = 28; shift >= 0; shift -= 4)
        {
            if (!out.append_char(kHex[(romCrc32 >> static_cast<unsigned>(shift)) & 0x0FU]))
            {
                return false;
            }
        }
        return out.append(ext);
    }

    [[nodiscard]] foundation::Status SaveSram(std::uint32_t romCrc32,
                                              std::span<const std::uint8_t> sram) noexcept
    {
        foundation::StaticString<64U> path{};
        return FormatSavePath(romCrc32, ".sav", path)
                   ? m_storage.WriteBinary(path.view(), sram)
                   : foundation::Status{foundation::StatusCode::PathTooLong};
    }

    [[nodiscard]] foundation::Expected<std::size_t> LoadSram(std::uint32_t romCrc32,
                                                             std::span<std::uint8_t> sram) noexcept
    {
        foundation::StaticString<64U> path{};
        return FormatSavePath(romCrc32, ".sav", path) ? m_storage.ReadBinary(path.view(), sram)
                                                      : foundation::unexpected(foundation::Status{
                                                            foundation::StatusCode::PathTooLong});
    }

    [[nodiscard]] foundation::Status EmitSquareWaveBeep(std::span<std::int16_t> scratch,
                                                        std::uint32_t sampleRateHz,
                                                        std::uint32_t freqHz,
                                                        std::int16_t amplitude) noexcept
    {
        if (m_audio == nullptr || sampleRateHz == 0U || freqHz == 0U || scratch.empty())
        {
            return foundation::Status::ok();
        }
        const std::uint32_t halfPeriod = std::max<std::uint32_t>(1U, sampleRateHz / (freqHz * 2U));
        for (std::size_t i = 0U; i < scratch.size(); ++i)
        {
            scratch[i] =
                (((i / halfPeriod) & 1U) == 0U) ? amplitude : static_cast<std::int16_t>(-amplitude);
        }
        return m_audio->SubmitPcmSamples(scratch, sampleRateHz);
    }

    void MoveCursor(std::int32_t delta) noexcept
    {
        m_cursor = (m_romCount == 0U) ? 0U
                                      : static_cast<std::size_t>(std::clamp<std::int64_t>(
                                            static_cast<std::int64_t>(m_cursor) + delta, 0,
                                            static_cast<std::int64_t>(m_romCount - 1U)));
    }

    [[nodiscard]] std::size_t RomCount() const noexcept { return m_romCount; }
    [[nodiscard]] std::size_t CursorIndex() const noexcept { return m_cursor; }
    [[nodiscard]] const RomCatalogEntry* RomAt(std::size_t i) const noexcept
    {
        return (i < m_romCount) ? &m_roms[i] : nullptr;
    }

private:
    IEmulatorStoragePort& m_storage;
    IEmulatorAudioSink* m_audio{nullptr};
    std::array<RomCatalogEntry, kMaxRoms> m_roms{};
    std::size_t m_romCount{0U};
    std::size_t m_cursor{0U};
};

} // namespace gbx::apps::emulators
