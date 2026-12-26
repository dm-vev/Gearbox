/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   UsbFastbootDevice.hpp
 *
 * Polled USB-OTG DWC2 Fastboot bulk transport implementing IBootTransport over
 * the ESP32-S3 ROM USB device controller. Uses static internal buffers with
 * zero heap allocation; must be polled from single-threaded recovery context.
 */

#pragma once

#include <string_view>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

/// USB Full-Speed Fastboot bulk transport backed by the ROM DWC2 stack.
class UsbFastbootDevice final : public IBootTransport
{
public:
    UsbFastbootDevice() noexcept = default;

    /// Switches the internal USB PHY to OTG DWC2 and enumerates with `serialNumber`.
    void Init(std::string_view serialNumber) noexcept;
    /// Services pending DWC2 interrupts and endpoint transfer state machines.
    void Poll() noexcept;

    /// Returns unread bytes currently buffered from the host BULK OUT endpoint.
    [[nodiscard]] usize AvailableBytes() noexcept override;
    /// Copies up to `maxLen` bytes from the RX ring buffer into `dst`.
    [[nodiscard]] usize Read(u8* dst, usize maxLen) noexcept override;
    /// Queues up to `len` bytes on the BULK IN endpoint toward the host.
    [[nodiscard]] usize Write(const u8* src, usize len) noexcept override;
    /// Returns true once the USB host has completed SET_CONFIGURATION.
    [[nodiscard]] bool IsConnected() noexcept override;
    /// Returns nominal Full-Speed USB link rate (12 Mbps).
    [[nodiscard]] u32 LinkSpeedMbps() const noexcept override { return 12; }

private:
    void SwitchPhyToOtg() noexcept;

    bool m_initialized{false};
};

} // namespace gbx::bootloader::esp32s3
