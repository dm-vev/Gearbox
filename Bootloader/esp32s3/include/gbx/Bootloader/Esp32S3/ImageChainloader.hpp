/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   ImageChainloader.hpp
 *
 * Validates ESP32-S3 flash images (headers, safe IRAM/DRAM/XIP segment bounds,
 * XOR checksum, and optional lockdown Ed25519 signature), programs MMU XIP
 * mappings, copies RAM segments, and transfers control. Zero heap allocation;
 * must run single-threaded on CPU0 with interrupts masked during handoff.
 */

#pragma once

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootCrypto.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::bootloader::esp32s3
{

/// ESP32-S3 ROM image magic byte (24-byte header + 8-byte segment headers).
inline constexpr u8 kEspImageMagic = 0xE9;
/// Virtual instruction-flash (IROM) XIP window bounds.
inline constexpr u32 kEspIromBase = 0x42000000;
inline constexpr u32 kEspIromEnd = 0x44000000;
/// Virtual data-flash (DROM) XIP window bounds.
inline constexpr u32 kEspDromBase = 0x3C000000;
inline constexpr u32 kEspDromEnd = 0x3E000000;
/// Physical IRAM base and reserved Stage2 text window that loads must not clobber.
inline constexpr u32 kEspIramBase = 0x40370000;
inline constexpr u32 kEspIramStage2Start = 0x403CA000;
inline constexpr u32 kEspIramStage2End = 0x403DC000;
/// Physical DRAM base and reserved Stage2 data window that loads must not clobber.
inline constexpr u32 kEspDramBase = 0x3FC80000;
inline constexpr u32 kEspDramStage2Start = 0x3FCD8000;
inline constexpr u32 kEspDramStage2End = 0x3FCE0000;

/// Summary produced by ImageChainloader::Validate().
struct ChainloadValidation
{
    u32 entryAddr{0};
    u8 segmentCount{0};
    u32 totalImageBytes{0};
    bool checksumValid{false};
};

/// Validates and chainloads an ESP32-S3 flash partition image from Stage2.
class ImageChainloader
{
public:
    explicit ImageChainloader(IBootFlashStorage& flash, Ed25519VerifyFn verifier = nullptr) noexcept
        : m_flash(flash)
        , m_verifier(verifier)
    {
    }

    /// @brief Injects the Ed25519 signature verifier used when `ProductionLockdown` is active.
    void SetEd25519Verifier(Ed25519VerifyFn verifier) noexcept { m_verifier = verifier; }

    /// @brief Validates the ESP32-S3 image header, segment ranges, and XOR checksum.
    [[nodiscard]] foundation::Status Validate(u32 partitionOffset, u32 partitionSize,
                                              ChainloadValidation& out) noexcept;

    /// @brief Enforces trailer SHA-256 + Ed25519 verification when `bcb.lock_state` is locked.
    [[nodiscard]] foundation::Status
    ValidateLockdownSignature(u32 partitionOffset, u32 partitionSize, u32 payloadBytes,
                              const BootControlBlock& bcb) noexcept;

    /// @brief Maps XIP IROM/DROM pages, copies safe IRAM/DRAM segments, enables caches,
    ///        and jumps to the image entry point. Returns an error if validation fails.
    [[nodiscard]] foundation::Status Chainload(u32 partitionOffset, u32 partitionSize) noexcept;

private:
    [[nodiscard]] foundation::Status ReadXorSegment(u32 flashOffset, u32 len, u8& xorAcc,
                                                    u32 copyTargetAddr, bool doCopy) noexcept;
    [[nodiscard]] static bool RangesOverlap(u32 aStart, u32 aEnd, u32 bStart, u32 bEnd) noexcept;
    [[nodiscard]] static bool IsIromAddr(u32 addr, u32 len) noexcept;
    [[nodiscard]] static bool IsDromAddr(u32 addr, u32 len) noexcept;
    [[nodiscard]] static bool IsSafeRamSegment(u32 addr, u32 len) noexcept;

    IBootFlashStorage& m_flash;
    Ed25519VerifyFn m_verifier{nullptr};
};

} // namespace gbx::bootloader::esp32s3
