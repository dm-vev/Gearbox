/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: GbxHostSystemRuntime
 * File:   HostDirectoryBlockBackend.hpp
 *
 * POSIX file-backed 512-byte sector block device (`sdcard.img`) implementing
 * `IBlockStorageBackend` for deterministic host simulator storage testing.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Devices/HostSimulatorDevice/BlockStorageBackend.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::simulator
{

/// @brief Maps a host directory (backed by `sdcard.img`) to 512-byte sectors.
class HostDirectoryBlockBackend final : public devices::host_simulator::IBlockStorageBackend
{
public:
    static constexpr std::uint32_t kSectorBytes = 512U;
    static constexpr std::size_t kMaxPathBytes = 256U;

    HostDirectoryBlockBackend() noexcept = default;
    ~HostDirectoryBlockBackend() override;

    HostDirectoryBlockBackend(const HostDirectoryBlockBackend&) = delete;
    HostDirectoryBlockBackend& operator=(const HostDirectoryBlockBackend&) = delete;

    [[nodiscard]] foundation::Status Open(std::string_view directoryPath, std::uint64_t totalBlocks,
                                          bool readOnly = false) noexcept;
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept;

    [[nodiscard]] std::uint32_t BlockSizeBytes() const noexcept override;
    [[nodiscard]] std::uint64_t TotalBlocks() const noexcept override;
    [[nodiscard]] bool IsReadOnly() const noexcept override;

    [[nodiscard]] foundation::Status
    ReadBlocks(std::uint64_t firstBlock, std::size_t blockCount,
               std::span<std::uint8_t> destination) noexcept override;
    [[nodiscard]] foundation::Status
    WriteBlocks(std::uint64_t firstBlock, std::size_t blockCount,
                std::span<const std::uint8_t> source) noexcept override;
    [[nodiscard]] foundation::Status EraseBlocks(std::uint64_t firstBlock,
                                                 std::size_t blockCount) noexcept override;
    [[nodiscard]] foundation::Status Flush() noexcept override;

private:
    [[nodiscard]] bool ValidateRange(std::uint64_t firstBlock, std::size_t blockCount,
                                     std::size_t bufferBytes) const noexcept;

    std::array<char, kMaxPathBytes> m_imagePath{};
    int m_fd{-1};
    std::uint64_t m_totalBlocks{0U};
    bool m_readOnly{false};
};

} // namespace gbx::simulator
