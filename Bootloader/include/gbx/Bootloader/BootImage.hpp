/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootImage.hpp
 *
 * Shared ESP image format and bounded inspection before activation or handoff.
 */
#pragma once

#include "gbx/Bootloader/BootPlatform.hpp"
#include <span>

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
    u32 crc32{0};
    u32 version{0};
};

inline constexpr u32 kEspImageHeaderBytes = 24;
inline constexpr u32 kEspSegmentHeaderBytes = 8;
inline constexpr u32 kMinImageBytes = 48;
inline constexpr u32 kVersionMagic = 0x56584247U; // GBXV, first DROM words in esp32s3_kernel.ld

[[nodiscard]] bool IsIromAddr(u32 addr, u32 len) noexcept;
[[nodiscard]] bool IsDromAddr(u32 addr, u32 len) noexcept;
[[nodiscard]] bool ValidHeader(std::span<const u8> header) noexcept;
[[nodiscard]] u32 FirmwareVersion(std::span<const u8> prefix) noexcept;
[[nodiscard]] Status InspectImage(IBootFlashStorage& flash, u32 offset, u32 limit,
                                  ChainloadValidation& out, void (*feed)(void*) noexcept = nullptr,
                                  void* context = nullptr) noexcept;
} // namespace gbx::bootloader::esp32s3
