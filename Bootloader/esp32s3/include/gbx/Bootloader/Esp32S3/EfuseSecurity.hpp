/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   EfuseSecurity.hpp
 *
 * Read-only eFuse security snapshot provider exposing factory MAC, derived
 * device serial, and hardware security flags. Static storage only; no heap.
 * Call Init() once on the boot core before querying from single-threaded code.
 */

#pragma once

#include <array>
#include <string_view>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

/// Reads ESP32-S3 eFuse identity and security fuse status into cached state.
class EfuseSecurity final : public ISecurityHardware
{
public:
    EfuseSecurity() noexcept = default;

    /// Latches factory MAC and formats the persistent device serial string.
    void Init() noexcept;
    /// Records whether a provisioned owner signing key was detected in storage.
    void SetOwnerKeyPresent(bool present) noexcept { m_ownerKeyPresent = present; }

    /// Returns the current hardware security flag snapshot from eFuse registers.
    [[nodiscard]] HardwareSecuritySnapshot ReadSnapshot() const noexcept override;
    /// Returns the formatted `GBX-<12-hex-MAC>` device serial view.
    [[nodiscard]] std::string_view DeviceSerial() const noexcept;
    /// Returns the cached 6-byte factory Wi-Fi/base MAC address.
    [[nodiscard]] std::array<u8, 6> FactoryMac() const noexcept { return m_mac; }

private:
    void FormatSerial() noexcept;

    std::array<u8, 6> m_mac{};
    TextBuffer<17> m_serial{"GBX-000000000000"};
    bool m_ownerKeyPresent{false};
};

} // namespace gbx::bootloader::esp32s3
