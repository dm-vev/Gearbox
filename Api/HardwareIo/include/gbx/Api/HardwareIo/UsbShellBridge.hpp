/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiHardwareIo
 * File:   UsbShellBridge.hpp
 *
 * Additive Layer 2 contracts for OS-runtime USB-C personality switching,
 * fastboot bootloader handoff reasons, and CDC-ACM serial shell lines.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Zero dynamic allocation; fixed-capacity POD structures only.
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace gbx::api::hardware_io
{

/// @brief Reason code recorded when OS runtime requests a one-shot reboot into USB Fastboot.
enum class UsbFastbootHandoffReason : std::uint8_t
{
    UserShellCommand = 0U,   ///< Triggered explicitly via CDC serial shell `fastboot` command.
    SettingsMenuAction = 1U, ///< Triggered from system settings UI.
    FirmwareUpdatePrep = 2U, ///< Triggered prior to host-pushed firmware flashing.
};

/// @brief Summary snapshot of USB-C personality switch policy constraints.
struct UsbModeSwitchPolicy
{
    bool allowMassStorage{true};    ///< True if microSD MSC export is permitted in this session.
    bool forceReadOnlyMsc{false};   ///< True to export microSD LUN read-only to the host PC.
    bool allowCdcSerialShell{true}; ///< True if CDC-ACM command shell input is accepted.
    bool allowFastbootReboot{true}; ///< True if one-shot BCB Fastboot handoff is permitted.
};

/// @brief Compact telemetry snapshot for USB Mass Storage and CDC-ACM activity.
struct UsbRuntimeTelemetry
{
    std::uint64_t mscReadBlocks{0ULL};  ///< Total 512-byte sectors read by USB host.
    std::uint64_t mscWriteBlocks{0ULL}; ///< Total 512-byte sectors written by USB host.
    std::uint64_t cdcRxBytes{0ULL};     ///< Total bytes received on CDC-ACM bulk OUT.
    std::uint64_t cdcTxBytes{0ULL};     ///< Total bytes transmitted on CDC-ACM bulk IN.
    std::uint32_t scsiErrorCount{0U};   ///< Count of CHECK CONDITION / unsupported commands.
    std::uint32_t modeSwitchCount{0U};  ///< Number of runtime USB personality transitions.
    bool hostEjected{false};            ///< True after host issued SCSI START STOP UNIT eject.
    bool fastbootHandoffPending{false}; ///< True once one-shot Fastboot BCB latch succeeded.
};

} // namespace gbx::api::hardware_io
