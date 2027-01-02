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
#include "gbx/Bootloader/BootImage.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::bootloader::esp32s3
{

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
    [[nodiscard]] Status ValidateSlot(u32 partitionOffset, u32 partitionSize,
                                      const ChainloadValidation& info) noexcept;
    [[nodiscard]] foundation::Status ReadXorSegment(u32 flashOffset, u32 len, u8& xorAcc,
                                                    u32 copyTargetAddr, bool doCopy) noexcept;
    IBootFlashStorage& m_flash;
    Ed25519VerifyFn m_verifier{nullptr};
};

} // namespace gbx::bootloader::esp32s3
