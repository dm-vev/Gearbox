/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3HmacEfuse.hpp
 *
 * ESP32-S3 hardware HMAC peripheral (`0x6003E000`) upstream key derivation
 * driver bound to unreadable eFuse key slots (`BLOCK_KEY0..BLOCK_KEY5` with
 * purpose `EFUSE_KEY_PURPOSE_HMAC_UP = 8`).
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Raw eFuse key bytes never enter CPU registers or SRAM on ESP32-S3.
 *   - Host builds execute identical RFC 2104 HMAC-SHA-256 semantics over
 *     explicitly injected test slot keys, delegating hashing to `Esp32S3CryptoAccel`.
 *
 * Concurrency:
 *   - Callers must serialize concurrent hardware accesses with a World0 crypto lock.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

/// @brief Verified ESP32-S3 TRM v1.x register map for the HMAC accelerator and eFuse key purpose
/// fields.
struct Esp32S3HmacRegs
{
    static constexpr std::uint32_t kHmacBase = 0x6003E000U;
    static constexpr std::uint32_t kSetStartReg = kHmacBase + 0x40U;
    static constexpr std::uint32_t kSetParaPurposeReg = kHmacBase + 0x44U;
    static constexpr std::uint32_t kSetParaKeyReg = kHmacBase + 0x48U;
    static constexpr std::uint32_t kSetParaFinishReg = kHmacBase + 0x4CU;
    static constexpr std::uint32_t kSetMessageOneReg = kHmacBase + 0x50U;
    static constexpr std::uint32_t kSetMessageIngReg = kHmacBase + 0x54U;
    static constexpr std::uint32_t kSetMessageEndReg = kHmacBase + 0x58U;
    static constexpr std::uint32_t kSetResultFinishReg = kHmacBase + 0x5CU;
    static constexpr std::uint32_t kQueryErrorReg = kHmacBase + 0x68U;
    static constexpr std::uint32_t kQueryBusyReg = kHmacBase + 0x6CU;
    static constexpr std::uint32_t kWrMessageMem = kHmacBase + 0x80U;
    static constexpr std::uint32_t kRdResultMem = kHmacBase + 0xC0U;
    static constexpr std::uint32_t kSetMessagePadReg = kHmacBase + 0xF0U;
    static constexpr std::uint32_t kOneBlockReg = kHmacBase + 0xF4U;

    static constexpr std::uint32_t kEfuseBase = 0x60007000U;
    static constexpr std::uint32_t kEfuseRdRepeatData1Reg = kEfuseBase + 0x34U;
    static constexpr std::uint32_t kEfuseRdRepeatData2Reg = kEfuseBase + 0x38U;
    static constexpr std::uint32_t kEfuseKeyPurposeHmacUp = 8U;

    static constexpr std::uint32_t kSystemPeripClkEn1Reg = 0x600C001CU;
    static constexpr std::uint32_t kSystemPeripRstEn1Reg = 0x600C0024U;
    static constexpr std::uint32_t kShaClkRstBit = 1U << 2U;
    static constexpr std::uint32_t kHmacClkRstBit = 1U << 5U;

    static constexpr std::uint32_t kDefaultPollLimit = 100'000U;
};

/// @brief ESP32-S3 eFuse-bound upstream HMAC-SHA-256 peripheral driver and key derivation helper.
class Esp32S3HmacEfuse
{
public:
    static constexpr std::uint8_t kKeySlotCount = 6U;
    static constexpr std::size_t kKeyBytes = 32U;
    static constexpr std::size_t kBlockBytes = 64U;
    static constexpr std::size_t kDigestBytes = 32U;
    static constexpr std::size_t kMaxDomainBytes = 48U;
    static constexpr std::size_t kMaxSaltBytes = 64U;
    static constexpr std::string_view kDerivationPrefix = "gbx.hmac.efuse.v1";

    /// @brief Constructs the driver with a bounded hardware busy-wait poll limit.
    explicit Esp32S3HmacEfuse(
        std::uint32_t pollLimit = Esp32S3HmacRegs::kDefaultPollLimit) noexcept;

    /// @brief Returns true when compiled for physical ESP32-S3 hardware registers.
    [[nodiscard]] bool IsHardwareBacked() const noexcept
    {
#if defined(GEARBOX_TARGET_ESP32S3)
        return true;
#else
        return false;
#endif
    }

    /// @brief Enables HMAC and SHA peripheral clocks and clears their reset bits.
    [[nodiscard]] foundation::Status Initialize() noexcept;

    /// @brief Reads the programmed eFuse purpose nibble for key block `slot` (`0..5`).
    [[nodiscard]] std::uint8_t ReadKeyPurpose(std::uint8_t slot) const noexcept;

    /// @brief Scans slots `0..5` and returns the first key slot configured for `HMAC_UP`.
    [[nodiscard]] foundation::Expected<std::uint8_t> FindUpstreamKeySlot() const noexcept;

    /// @brief Returns true if `slot` is in range and provisioned with purpose `HMAC_UP`.
    [[nodiscard]] bool IsKeySlotReady(std::uint8_t slot) const noexcept;

    /// @brief Computes `HMAC-SHA256(eFuse[slot], message)` in upstream software mode.
    [[nodiscard]] foundation::Status
    ComputeUpstreamHmac(std::uint8_t slot, std::span<const std::uint8_t> message,
                        std::span<std::uint8_t, kDigestBytes> outDigest) noexcept;

    /// @brief Derives a domain-separated 256-bit device-bound key using eFuse slot `slot`.
    [[nodiscard]] foundation::Status
    DeriveDeviceBoundKey(std::uint8_t slot, std::string_view domainLabel,
                         std::span<const std::uint8_t> salt,
                         std::span<std::uint8_t, kDigestBytes> outKey) noexcept;

#if !defined(GEARBOX_TARGET_ESP32S3)
    /// @brief Provisions a simulated eFuse `HMAC_UP` slot key for deterministic host testing.
    [[nodiscard]] foundation::Status
    SetHostSlotKey(std::uint8_t slot, std::span<const std::uint8_t, kKeyBytes> key,
                   std::uint8_t purpose =
                       static_cast<std::uint8_t>(Esp32S3HmacRegs::kEfuseKeyPurposeHmacUp)) noexcept;

    /// @brief Zeroizes all simulated host eFuse key slots and clears purpose metadata.
    void ClearHostSlotKeys() noexcept;
#endif

private:
    [[maybe_unused]] std::uint32_t m_pollLimit{Esp32S3HmacRegs::kDefaultPollLimit};
    bool m_initialized{false};
#if !defined(GEARBOX_TARGET_ESP32S3)
    std::array<std::array<std::uint8_t, kKeyBytes>, kKeySlotCount> m_hostKeys{};
    std::array<std::uint8_t, kKeySlotCount> m_hostPurposes{};
#endif
};

} // namespace gbx::hardware::realizations
