/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   BlockStorageBackend.hpp
 *
 * Injectable 512-byte block storage backend interface consumed by
 * `VirtualSdStorageDevice`. Isolates host POSIX file/image I/O strictly inside
 * `Simulator/` so Layer 1 device models remain freestanding and deterministic.
 *
 * Invariants:
 *   - All offsets and counts are expressed in logical blocks of
 *     `BlockSizeBytes()`.
 *   - Zero dynamic allocation; callers supply contiguous `std::span` buffers.
 *
 * Concurrency:
 *   - Single-threaded host simulator context; no internal locking is performed.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::devices::host_simulator
{

/// @brief Abstract block storage backend injected into `VirtualSdStorageDevice`.
///
/// Decouples SD protocol bookkeeping (media generation, statistics, bounds
/// checks) from the backing medium (in-memory array, sparse host file, etc.).
class IBlockStorageBackend
{
public:
    virtual ~IBlockStorageBackend() = default;

    /// @brief Returns the logical sector size in bytes (typically 512).
    [[nodiscard]] virtual std::uint32_t BlockSizeBytes() const noexcept = 0;

    /// @brief Returns total addressable logical block count on the medium.
    [[nodiscard]] virtual std::uint64_t TotalBlocks() const noexcept = 0;

    /// @brief Returns true if writes and erases must be rejected as read-only.
    [[nodiscard]] virtual bool IsReadOnly() const noexcept = 0;

    /// @brief Reads `blockCount` contiguous blocks starting at `firstBlock`.
    /// @param firstBlock  Zero-based starting logical block index.
    /// @param blockCount  Number of logical blocks to transfer.
    /// @param destination Output span of at least `blockCount * BlockSizeBytes()`.
    /// @return `StatusCode::Ok` on success, or a bounds/I/O error status.
    [[nodiscard]] virtual foundation::Status
    ReadBlocks(std::uint64_t firstBlock, std::size_t blockCount,
               std::span<std::uint8_t> destination) noexcept = 0;

    /// @brief Writes `blockCount` contiguous blocks starting at `firstBlock`.
    /// @param firstBlock Zero-based starting logical block index.
    /// @param blockCount Number of logical blocks to transfer.
    /// @param source     Input span of at least `blockCount * BlockSizeBytes()`.
    /// @return `StatusCode::Ok` on success, or a read-only/bounds/I/O error.
    [[nodiscard]] virtual foundation::Status
    WriteBlocks(std::uint64_t firstBlock, std::size_t blockCount,
                std::span<const std::uint8_t> source) noexcept = 0;

    /// @brief Erases (resets to media erase value) a contiguous range of blocks.
    /// @param firstBlock Zero-based starting logical block index.
    /// @param blockCount Number of logical blocks to erase.
    /// @return `StatusCode::Ok` on success, or a read-only/bounds/I/O error.
    [[nodiscard]] virtual foundation::Status EraseBlocks(std::uint64_t firstBlock,
                                                         std::size_t blockCount) noexcept = 0;

    /// @brief Flushes any buffered host writes to durable backing storage.
    [[nodiscard]] virtual foundation::Status Flush() noexcept = 0;
};

} // namespace gbx::devices::host_simulator
