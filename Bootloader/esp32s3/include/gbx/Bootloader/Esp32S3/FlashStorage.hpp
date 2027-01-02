/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   FlashStorage.hpp
 *
 * ROM-backed SPI NOR flash driver implementing IBootFlashStorage with optional
 * instruction/data cache suspend for XIP-safe writes and erases. Zero heap
 * allocation; caller must serialize access and avoid calling from ISRs.
 */

#pragma once

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

/// Optional peer-core parking callbacks invoked before/after XIP cache suspension.
struct FlashCoreParkCallbacks
{
    bool (*parkOtherCore)(void* ctx) noexcept {nullptr};
    void (*resumeOtherCore)(void* ctx) noexcept {nullptr};
    void* ctx{nullptr};
};

/// Concrete SPI NOR flash backend backed by ESP32-S3 ROM SPI routines.
class FlashStorage final : public IBootFlashStorage
{
public:
    /// @param useCacheSuspend Suspend XIP caches around ROM erase/program ops.
    explicit FlashStorage(bool useCacheSuspend = false) noexcept
        : m_useCacheSuspend(useCacheSuspend)
    {
    }

    /// Configures SPI flash geometry and attaches ROM flash routines.
    [[nodiscard]] foundation::Status Init() noexcept;

    /// Registers optional peer-core park/resume callbacks guarding SPI1 flash ops.
    void SetCoreParkCallbacks(const FlashCoreParkCallbacks& callbacks) noexcept
    {
        m_parkCallbacks = callbacks;
    }

    /// Returns total addressable flash size in bytes.
    [[nodiscard]] u32 TotalBytes() const noexcept override;
    /// Returns the erase sector granularity in bytes (4096).
    [[nodiscard]] u32 SectorBytes() const noexcept override;
    /// Reads `len` bytes starting at `offset` into `dst`.
    [[nodiscard]] foundation::Status Read(u32 offset, u8* dst, usize len) noexcept override;
    /// Erases the 4 KiB sector at sector-aligned `offset`.
    [[nodiscard]] foundation::Status EraseSector(u32 offset) noexcept override;
    /// Programs `len` bytes from `src` starting at `offset`.
    [[nodiscard]] foundation::Status Write(u32 offset, const u8* src, usize len) noexcept override;

private:
    FlashCoreParkCallbacks m_parkCallbacks{};
    bool m_useCacheSuspend{false};
    bool m_initialized{false};
};

} // namespace gbx::bootloader::esp32s3
