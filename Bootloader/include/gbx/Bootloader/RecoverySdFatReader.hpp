/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoverySdFatReader.hpp
 *
 * Compact self-contained read-only FAT32 file locator and sequential streamer
 * over `IMassStorageBlockDevice` for Recovery `InstallSdUpdate` reading
 * `/update/gearbox_ota.bin` (logical `/sd/update/gearbox_ota.bin`).
 *
 * Invariants:
 *   - Freestanding C++20; zero dynamic allocation; zero `Hardware/` dependencies.
 *   - Caller owns the 512-byte sector bounce buffer (zero static `.bss`).
 */

#pragma once

#include <span>
#include <string_view>

#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/UsbMscBotProtocol.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::bootloader
{

/// @brief Compact read-only FAT32 stream reader for locating and streaming SD OTA images.
class RecoverySdFatReader
{
public:
    static constexpr u32 kEocThreshold = 0x0FFFFFF8U;

    struct FileHandle
    {
        u32 startCluster{0U};
        u32 currentCluster{0U};
        u32 fileSizeBytes{0U};
        u32 bytesRead{0U};
        u32 sectorInCluster{0U};
        u32 offsetInSector{0U};
        bool valid{false};
    };

    /// @brief Constructs a FAT32 reader bound to a block device and 512-byte sector buffer.
    RecoverySdFatReader(IMassStorageBlockDevice& device,
                        std::span<u8, kMscSectorBytes> sectorBuffer) noexcept;

    /// @brief Parses MBR/BPB headers and mounts the first FAT32 volume on the block device.
    [[nodiscard]] foundation::Status Mount() noexcept;

    /// @brief Opens a slash-delimited 8.3 path (e.g. `"/update/gearbox_ota.bin"`).
    [[nodiscard]] foundation::Status OpenFile(std::string_view path, FileHandle& outFile) noexcept;

    /// @brief Reads up to `maxBytes` sequentially from `file`, following FAT32 cluster chains.
    [[nodiscard]] usize ReadFile(FileHandle& file, u8* dst, usize maxBytes) noexcept;

    [[nodiscard]] bool IsMounted() const noexcept { return m_mounted; }

private:
    [[nodiscard]] u32 ClusterToLba(u32 cluster) const noexcept;
    [[nodiscard]] u32 NextCluster(u32 cluster) noexcept;
    [[nodiscard]] bool FindEntryInDir(u32 dirStartCluster, std::string_view name83, bool expectDir,
                                      u32& outCluster, u32& outSize) noexcept;
    static void FormatShortName(std::string_view component, u8 out11[11]) noexcept;

    IMassStorageBlockDevice& m_dev;
    std::span<u8, kMscSectorBytes> m_buf;
    u32 m_fatStartLba{0U};
    u32 m_dataStartLba{0U};
    u32 m_sectorsPerCluster{0U};
    u32 m_rootCluster{0U};
    u32 m_fatSectors{0U};
    bool m_mounted{false};
};

} // namespace gbx::bootloader
