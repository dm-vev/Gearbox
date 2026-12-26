/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualSdStorageDevice.hpp
 *
 * Virtual 512-byte sector SD card adapter implementing `IBlockStorageDevice`
 * over an injectable `IBlockStorageBackend`. Tracks media generation numbers,
 * card-absent errors, and cumulative block/byte transfer statistics.
 *
 * Invariants:
 *   - Non-owning pointer `m_backend` may be null (reported as media absent).
 *   - Zero dynamic allocation; all I/O delegates directly to `m_backend`.
 *
 * Concurrency:
 *   - Single-threaded simulator execution; no internal locking.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Devices/HostSimulatorDevice/BlockStorageBackend.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"

namespace gbx::devices::host_simulator
{

/// @brief 512-byte sector virtual SD device backed by an injectable `IBlockStorageBackend`.
class VirtualSdStorageDevice final : public hardware::abstract::IBlockStorageDevice
{
public:
    /// @brief Constructs the virtual SD adapter optionally bound to `backend`.
    /// @param backend Non-owning storage backend pointer, or `nullptr` if no card is inserted.
    explicit VirtualSdStorageDevice(IBlockStorageBackend* backend = nullptr) noexcept;

    /// @brief Attaches or detaches (`nullptr`) the backing block storage medium.
    /// @param backend Non-owning pointer; must outlive subsequent I/O operations.
    void AttachBackend(IBlockStorageBackend* backend) noexcept;

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "VirtualHostSdStorage";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(hardware::abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] hardware::abstract::HardwarePowerState power_state() const noexcept override;

    [[nodiscard]] bool is_media_present() const noexcept override;
    [[nodiscard]] bool is_write_protected() const noexcept override;
    [[nodiscard]] std::uint32_t media_generation() const noexcept override;
    [[nodiscard]] foundation::Expected<std::uint32_t> probe_media() noexcept override;
    [[nodiscard]] hardware::abstract::BlockStorageGeometry geometry() const noexcept override;
    [[nodiscard]] foundation::Status read_card_identification(
        hardware::abstract::BlockCardIdentification& outIdentification) const noexcept override;
    [[nodiscard]] foundation::Status
    read_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                std::span<std::uint8_t> destination) noexcept override;
    [[nodiscard]] foundation::Status
    write_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                 std::span<const std::uint8_t> source) noexcept override;
    [[nodiscard]] foundation::Status erase_blocks(std::uint64_t firstBlock,
                                                  std::size_t blockCount) noexcept override;
    [[nodiscard]] foundation::Status flush() noexcept override;
    [[nodiscard]] hardware::abstract::BlockStorageStatistics statistics() const noexcept override;

private:
    hardware::abstract::HardwarePowerState m_powerState{
        hardware::abstract::HardwarePowerState::Active}; ///< Simulated power mode.
    IBlockStorageBackend* m_backend{nullptr};            ///< Non-owning backing storage medium.
    std::uint32_t m_generation{0U}; ///< Incremented whenever media changes/probes.
    hardware::abstract::BlockStorageStatistics m_stats{}; ///< Cumulative read/write/error counts.
};

} // namespace gbx::devices::host_simulator
