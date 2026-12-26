/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckPlusCrypto.hpp
 *
 * Mutex-serialized ESP32-S3 hardware cryptographic accelerator bindings
 * (`Esp32S3CryptoAccel` + `Esp32S3HmacEfuse`) and power-mode enum adapters
 * bridging Layer 3 `PowerGovernor` targets to Layer 1 hardware controllers.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - All hardware SHA/AES/TRNG/HMAC invocations serialize under a spin lock
 *     so dual-core callers never interleave accelerator register sequences.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Security/CryptoBackendHook.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/Esp32S3/PeripheralPowerEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Environment/PowerProfileService/PowerGovernor.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"
#include "gbx/Hardware/Realizations/Esp32S3HmacEfuse.hpp"

namespace gbx::system_image::detail
{

namespace esp = gbx::bootloader::esp32s3;
namespace pwr = gbx::environment::power_profile_service;
using gbx::apps::profiles::ProfileId;

/// @brief Serialized container pairing ESP32-S3 SHA/AES/TRNG and eFuse HMAC drivers.
struct TDeckCryptoContext
{
    foundation::InterruptSafeSpinLock m_lock{};
    hardware::realizations::Esp32S3CryptoAccel m_accel{};
    hardware::realizations::Esp32S3HmacEfuse m_hmac{};
    std::uint8_t m_hmacKeySlot{0xFFU};
    bool m_accelReady{false};
    bool m_hmacReady{false};

    /// @brief Initializes SHA/AES/TRNG and probes eFuse key slots `0..5` for `HMAC_UP`.
    /// @return True if the primary crypto accelerator initialized cleanly.
    [[nodiscard]] bool Initialize() noexcept
    {
        const foundation::ScopedInterruptLock guard(m_lock);
        m_accelReady = m_accel.Initialize().is_ok();
        if (m_hmac.Initialize().is_ok())
        {
            const auto slot = m_hmac.FindUpstreamKeySlot();
            if (slot.has_value())
            {
                m_hmacKeySlot = slot.value();
                m_hmacReady = true;
            }
        }
        return m_accelReady;
    }

    /// @brief Derives a 256-bit device-bound key using the provisioned eFuse HMAC slot.
    [[nodiscard]] foundation::Status
    DeriveDeviceKey(std::string_view domainLabel, std::span<const std::uint8_t> salt,
                    std::span<std::uint8_t, hardware::realizations::Esp32S3HmacEfuse::kDigestBytes>
                        outKey) noexcept
    {
        const foundation::ScopedInterruptLock guard(m_lock);
        if (!m_hmacReady ||
            m_hmacKeySlot >= hardware::realizations::Esp32S3HmacEfuse::kKeySlotCount)
        {
            return foundation::StatusCode::InvalidState;
        }
        return m_hmac.DeriveDeviceBoundKey(m_hmacKeySlot, domainLabel, salt, outKey);
    }
};

/// @brief Mutex-serialized hardware SHA-256 single-block callback for `CryptoHardwareBackend`.
inline bool HwSha256Block(void* ctx, std::uint32_t stateWords[8],
                          const std::uint8_t block[64]) noexcept
{
    static constexpr std::array<std::uint32_t, 8U> kIv{
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U,
    };
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        if (stateWords[i] != kIv[i])
        {
            return false;
        }
    }
    auto* crypto = static_cast<TDeckCryptoContext*>(ctx);
    const foundation::ScopedInterruptLock guard(crypto->m_lock);
    hardware::realizations::Sha256BlockState st{};
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        st.words[i] = stateWords[i];
    }
    if (!crypto->m_accel.Sha256Block(st, std::span<const std::uint8_t, 64>{block, 64U}).is_ok())
    {
        return false;
    }
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        stateWords[i] = st.words[i];
    }
    return true;
}

/// @brief Mutex-serialized hardware AES-256 ECB single-block callback.
inline bool HwAes256EncryptBlock(void* ctx, const std::uint8_t key[32], const std::uint8_t pt[16],
                                 std::uint8_t ct[16]) noexcept
{
    auto* crypto = static_cast<TDeckCryptoContext*>(ctx);
    const foundation::ScopedInterruptLock guard(crypto->m_lock);
    return crypto->m_accel
        .Aes256EncryptBlock(std::span<const std::uint8_t, 32>{key, 32U},
                            std::span<const std::uint8_t, 16>{pt, 16U},
                            std::span<std::uint8_t, 16>{ct, 16U})
        .is_ok();
}

/// @brief Mutex-serialized hardware TRNG 32-bit word callback.
inline bool HwTrngWord(void* ctx, std::uint32_t* outWord) noexcept
{
    if (outWord == nullptr)
    {
        return false;
    }
    auto* crypto = static_cast<TDeckCryptoContext*>(ctx);
    const foundation::ScopedInterruptLock guard(crypto->m_lock);
    const auto res = crypto->m_accel.ReadTrngWord();
    if (!res.has_value())
    {
        return false;
    }
    *outWord = res.value();
    return true;
}

/// @brief Maps desktop profile selector enum to `PowerGovernor` profile kind.
[[nodiscard]] inline pwr::PowerProfileKind MapProfile(ProfileId id) noexcept
{
    switch (id)
    {
    case ProfileId::Silent:
        return pwr::PowerProfileKind::Silent;
    case ProfileId::Outdoor:
        return pwr::PowerProfileKind::FieldMesh;
    case ProfileId::Eco:
        return pwr::PowerProfileKind::BatterySaver;
    case ProfileId::Airplane:
        return pwr::PowerProfileKind::Airplane;
    default:
        return pwr::PowerProfileKind::Normal;
    }
}

/// @brief Maps requested CPU frequency (MHz) to `PowerControlEsp32S3` DFS step.
[[nodiscard]] inline esp::CpuFreqProfileMhz MapCpuFreq(std::uint16_t mhz) noexcept
{
    if (mhz <= 40U)
    {
        return esp::CpuFreqProfileMhz::Xtal40;
    }
    if (mhz <= 80U)
    {
        return esp::CpuFreqProfileMhz::Pll80;
    }
    return (mhz <= 160U) ? esp::CpuFreqProfileMhz::Pll160 : esp::CpuFreqProfileMhz::Pll240;
}

/// @brief Maps `PowerGovernor` LoRa mode to SX1262 hardware power enum.
[[nodiscard]] inline esp::LoraHardwarePowerMode MapLoraMode(pwr::GovernorLoraMode mode) noexcept
{
    switch (mode)
    {
    case pwr::GovernorLoraMode::Off:
        return esp::LoraHardwarePowerMode::ColdSleep;
    case pwr::GovernorLoraMode::WarmSleep:
        return esp::LoraHardwarePowerMode::WarmSleep;
    case pwr::GovernorLoraMode::PowerSaveRx:
        return esp::LoraHardwarePowerMode::PowerSaveRx;
    case pwr::GovernorLoraMode::BoostedRx:
        return esp::LoraHardwarePowerMode::BoostedRx;
    default:
        return esp::LoraHardwarePowerMode::RxDutyCycle;
    }
}

} // namespace gbx::system_image::detail
