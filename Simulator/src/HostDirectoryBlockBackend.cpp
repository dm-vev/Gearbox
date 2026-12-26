/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: GbxHostSystemRuntime
 * File:   HostDirectoryBlockBackend.cpp
 *
 * POSIX `pread`/`pwrite`/`fsync` implementation of `HostDirectoryBlockBackend`
 * backed by a fixed-size `sdcard.img` file with overflow-checked range checks.
 */

#include "gbx/Simulator/HostDirectoryBlockBackend.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <unistd.h>

namespace gbx::simulator
{

namespace
{

[[nodiscard]] foundation::Status
BuildImagePath(std::string_view directoryPath,
               std::array<char, HostDirectoryBlockBackend::kMaxPathBytes>& outPath) noexcept
{
    static constexpr std::string_view kSuffix = "/sdcard.img";
    if (directoryPath.empty() || directoryPath.size() + kSuffix.size() >= outPath.size())
    {
        return foundation::StatusCode::PathTooLong;
    }
    std::memcpy(outPath.data(), directoryPath.data(), directoryPath.size());
    std::memcpy(outPath.data() + directoryPath.size(), kSuffix.data(), kSuffix.size());
    outPath[directoryPath.size() + kSuffix.size()] = '\0';
    return foundation::Status::ok();
}

} // namespace

HostDirectoryBlockBackend::~HostDirectoryBlockBackend()
{
    Close();
}

foundation::Status HostDirectoryBlockBackend::Open(std::string_view directoryPath,
                                                   std::uint64_t totalBlocks,
                                                   bool readOnly) noexcept
{
    Close();
    if (totalBlocks == 0U ||
        totalBlocks >
            (static_cast<std::uint64_t>(std::numeric_limits<off_t>::max()) / kSectorBytes))
    {
        return foundation::StatusCode::InvalidArgument;
    }

    std::array<char, kMaxPathBytes> candidatePath{};
    if (const foundation::Status st = BuildImagePath(directoryPath, candidatePath); !st.is_ok())
    {
        return st;
    }

    std::array<char, kMaxPathBytes> dirBuf{};
    std::memcpy(dirBuf.data(), directoryPath.data(), directoryPath.size());
    dirBuf[directoryPath.size()] = '\0';
    if (::mkdir(dirBuf.data(), 0755) != 0 && errno != EEXIST)
    {
        return foundation::StatusCode::InputOutputError;
    }

    const int flags = readOnly ? O_RDONLY : (O_RDWR | O_CREAT);
    const int fd = ::open(candidatePath.data(), flags, 0644);
    if (fd < 0)
    {
        return foundation::StatusCode::InputOutputError;
    }
    const auto targetBytes = static_cast<off_t>(totalBlocks * kSectorBytes);
    if (!readOnly && ::ftruncate(fd, targetBytes) != 0)
    {
        (void)::close(fd);
        return foundation::StatusCode::InputOutputError;
    }

    m_imagePath = candidatePath;
    m_fd = fd;
    m_totalBlocks = totalBlocks;
    m_readOnly = readOnly;
    return foundation::Status::ok();
}

void HostDirectoryBlockBackend::Close() noexcept
{
    if (m_fd >= 0)
    {
        (void)::close(m_fd);
        m_fd = -1;
    }
    m_totalBlocks = 0U;
    m_readOnly = false;
}

bool HostDirectoryBlockBackend::IsOpen() const noexcept
{
    return m_fd >= 0;
}

std::uint32_t HostDirectoryBlockBackend::BlockSizeBytes() const noexcept
{
    return kSectorBytes;
}

std::uint64_t HostDirectoryBlockBackend::TotalBlocks() const noexcept
{
    return m_totalBlocks;
}

bool HostDirectoryBlockBackend::IsReadOnly() const noexcept
{
    return m_readOnly;
}

bool HostDirectoryBlockBackend::ValidateRange(std::uint64_t firstBlock, std::size_t blockCount,
                                              std::size_t bufferBytes) const noexcept
{
    if (m_fd < 0 || firstBlock > m_totalBlocks || blockCount > (m_totalBlocks - firstBlock))
    {
        return false;
    }
    if (blockCount > (std::numeric_limits<std::size_t>::max() / kSectorBytes))
    {
        return false;
    }
    return bufferBytes >= (blockCount * kSectorBytes);
}

foundation::Status
HostDirectoryBlockBackend::ReadBlocks(std::uint64_t firstBlock, std::size_t blockCount,
                                      std::span<std::uint8_t> destination) noexcept
{
    if (!ValidateRange(firstBlock, blockCount, destination.size()))
    {
        return foundation::StatusCode::OutOfRange;
    }
    const std::size_t totalBytes = blockCount * kSectorBytes;
    const auto offset = static_cast<off_t>(firstBlock * kSectorBytes);
    std::size_t done = 0U;
    while (done < totalBytes)
    {
        const ssize_t n = ::pread(m_fd, destination.data() + done, totalBytes - done,
                                  offset + static_cast<off_t>(done));
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            return foundation::StatusCode::InputOutputError;
        }
        done += static_cast<std::size_t>(n);
    }
    return foundation::Status::ok();
}

foundation::Status
HostDirectoryBlockBackend::WriteBlocks(std::uint64_t firstBlock, std::size_t blockCount,
                                       std::span<const std::uint8_t> source) noexcept
{
    if (m_readOnly)
    {
        return foundation::StatusCode::ReadOnlyFileSystem;
    }
    if (!ValidateRange(firstBlock, blockCount, source.size()))
    {
        return foundation::StatusCode::OutOfRange;
    }
    const std::size_t totalBytes = blockCount * kSectorBytes;
    const auto offset = static_cast<off_t>(firstBlock * kSectorBytes);
    std::size_t done = 0U;
    while (done < totalBytes)
    {
        const ssize_t n = ::pwrite(m_fd, source.data() + done, totalBytes - done,
                                   offset + static_cast<off_t>(done));
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            return foundation::StatusCode::InputOutputError;
        }
        done += static_cast<std::size_t>(n);
    }
    return foundation::Status::ok();
}

foundation::Status HostDirectoryBlockBackend::EraseBlocks(std::uint64_t firstBlock,
                                                          std::size_t blockCount) noexcept
{
    if (m_fd < 0)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    if (m_readOnly)
    {
        return foundation::StatusCode::ReadOnlyFileSystem;
    }
    if (!ValidateRange(firstBlock, blockCount, blockCount * kSectorBytes))
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::array<std::uint8_t, kSectorBytes> zeros{};
    zeros.fill(0U);
    for (std::size_t i = 0U; i < blockCount; ++i)
    {
        const foundation::Status st = WriteBlocks(firstBlock + i, 1U, zeros);
        if (!st.is_ok())
        {
            return st;
        }
    }
    return foundation::Status::ok();
}

foundation::Status HostDirectoryBlockBackend::Flush() noexcept
{
    if (m_fd < 0)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    return (::fsync(m_fd) == 0) ? foundation::Status::ok()
                                : foundation::Status{foundation::StatusCode::InputOutputError};
}

} // namespace gbx::simulator
