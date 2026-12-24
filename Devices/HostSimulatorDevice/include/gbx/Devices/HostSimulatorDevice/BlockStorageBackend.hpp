#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"

namespace gbx::devices::host_simulator
{

// Injectable 512-byte block storage backend used by VirtualSdStorageDevice.
// Keeps host POSIX filesystem dependencies strictly inside Simulator/.
class IBlockStorageBackend
{
public:
    virtual ~IBlockStorageBackend() = default;

    [[nodiscard]] virtual std::uint32_t BlockSizeBytes() const noexcept = 0;
    [[nodiscard]] virtual std::uint64_t TotalBlocks() const noexcept = 0;
    [[nodiscard]] virtual bool IsReadOnly() const noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    ReadBlocks(std::uint64_t firstBlock, std::size_t blockCount,
               std::span<std::uint8_t> destination) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    WriteBlocks(std::uint64_t firstBlock, std::size_t blockCount,
                std::span<const std::uint8_t> source) noexcept = 0;

    [[nodiscard]] virtual foundation::Status EraseBlocks(std::uint64_t firstBlock,
                                                         std::size_t blockCount) noexcept = 0;

    [[nodiscard]] virtual foundation::Status Flush() noexcept = 0;
};

} // namespace gbx::devices::host_simulator
