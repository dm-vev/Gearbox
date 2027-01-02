/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckRadioProfile.hpp
 *
 * Validated SX1262 profiles shared by setup and live protocol changes.
 */
#pragma once
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sx1262Transceiver.hpp"

namespace gbx::system_image::detail
{
namespace hw = hardware::realizations;
inline bool SupportedPreset(api::mesh_radio::MeshProtocolKind protocol,
                            api::mesh_radio::ModemPresetKind preset) noexcept
{
    using P = api::mesh_radio::ModemPresetKind;
    using K = api::mesh_radio::MeshProtocolKind;
    if (protocol == K::MeshCore)
    {
        return preset == P::MeshCoreStandard || preset == P::MeshCoreEuNarrow ||
               preset == P::MeshCoreUsNarrow || preset == P::MeshCoreUsStandard;
    }
    return protocol == K::Meshtastic && preset <= P::ShortTurbo;
}
inline hw::Sx1262Bandwidth MapBandwidth(std::uint32_t hz) noexcept
{
    if (hz >= 500000U)
    {
        return hw::Sx1262Bandwidth::Bw500k;
    }
    if (hz >= 250000U)
    {
        return hw::Sx1262Bandwidth::Bw250k;
    }
    if (hz >= 125000U)
    {
        return hw::Sx1262Bandwidth::Bw125k;
    }
    return hw::Sx1262Bandwidth::Bw62k5;
}

inline std::uint32_t BandwidthHz(hw::Sx1262Bandwidth bw) noexcept
{
    using B = hw::Sx1262Bandwidth;
    switch (bw)
    {
    case B::Bw62k5:
        return 62500U;
    case B::Bw125k:
        return 125000U;
    case B::Bw250k:
        return 250000U;
    case B::Bw500k:
        return 500000U;
    default:
        return 0U;
    }
}

inline hw::Sx1262RfProfile MakeRfProfile(hw::Sx1262RfProfile profile,
                                         const api::mesh_radio::LoRaModulationParams& mod,
                                         std::uint32_t hz, std::int8_t power) noexcept
{
    profile.frequencyHz = hz;
    profile.bandwidth = MapBandwidth(mod.bandwidth_hz);
    profile.spreadingFactor = mod.spreading_factor;
    profile.syncWord = mod.sync_word;
    profile.codingRate =
        static_cast<hw::Sx1262CodingRate>(static_cast<std::uint8_t>(mod.coding_rate) - 4U);
    profile.preambleLength = mod.preamble_symbols;
    profile.crcEnabled = mod.crc_enabled;
    profile.lowDataRateOptimize = mod.uses_low_data_rate_optimization();
    profile.txPowerDbm = power;
    return profile;
}
} // namespace gbx::system_image::detail
