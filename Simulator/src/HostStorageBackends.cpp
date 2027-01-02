/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostStorageBackends.cpp
 *
 * POSIX file-backed 2 MiB NOR flash (`flash.img`), recursive directory helper,
 * and `/dev/urandom` TRNG crypto hook. RTC & boot flash mocks live in
 * `HostRtcBootMocks.cpp`.
 */

#include "gbx/Simulator/HostStorageBackends.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "gbx/Api/Security/CryptoBackendHook.hpp"

namespace gbx::simulator
{
namespace
{

[[nodiscard]] bool BuildFlashPath(std::string_view dirPath,
                                  std::array<char, HostNorFlashPort::kMaxPathBytes>& out) noexcept
{
    static constexpr std::string_view kSuffix = "/flash.img";
    if (dirPath.empty() || dirPath.size() + kSuffix.size() >= out.size())
    {
        return false;
    }
    std::memcpy(out.data(), dirPath.data(), dirPath.size());
    std::memcpy(out.data() + dirPath.size(), kSuffix.data(), kSuffix.size());
    out[dirPath.size() + kSuffix.size()] = '\0';
    return true;
}

[[nodiscard]] bool FillErasedImage(int fd, std::uint32_t totalBytes) noexcept
{
    std::array<std::uint8_t, HostNorFlashPort::kSectorBytes> erased{};
    erased.fill(0xFFU);
    std::uint32_t off = 0U;
    while (off < totalBytes)
    {
        const ssize_t n = ::pwrite(fd, erased.data(), erased.size(), static_cast<off_t>(off));
        if (n < 0 && errno == EINTR)
        {
            continue;
        }
        if (n <= 0)
        {
            return false;
        }
        off += static_cast<std::uint32_t>(n);
    }
    return ::fsync(fd) == 0;
}

[[nodiscard]] bool HostTrngWord(void*, std::uint32_t* outWord) noexcept
{
    if (outWord == nullptr)
    {
        return false;
    }
    const int fd = ::open("/dev/urandom", O_RDONLY);
    if (fd < 0)
    {
        return false;
    }
    std::uint32_t word = 0U;
    const ssize_t n = ::read(fd, &word, sizeof(word));
    (void)::close(fd);
    if (n != static_cast<ssize_t>(sizeof(word)))
    {
        return false;
    }
    *outWord = word;
    return true;
}

const gbx::api::security::CryptoHardwareBackend kHostCryptoBackend{nullptr, nullptr, &HostTrngWord,
                                                                   nullptr};

} // namespace

foundation::Status EnsureHostDirectory(std::string_view dirPath) noexcept
{
    if (dirPath.empty() || dirPath.size() >= HostNorFlashPort::kMaxPathBytes)
    {
        return foundation::StatusCode::PathTooLong;
    }
    std::array<char, HostNorFlashPort::kMaxPathBytes> buf{};
    std::memcpy(buf.data(), dirPath.data(), dirPath.size());
    buf[dirPath.size()] = '\0';
    for (std::size_t i = 1U; i < dirPath.size(); ++i)
    {
        if (buf[i] == '/')
        {
            buf[i] = '\0';
            if (::mkdir(buf.data(), 0755) != 0 && errno != EEXIST)
            {
                return foundation::StatusCode::InputOutputError;
            }
            buf[i] = '/';
        }
    }
    if (::mkdir(buf.data(), 0755) != 0 && errno != EEXIST)
    {
        return foundation::StatusCode::InputOutputError;
    }
    return foundation::Status::ok();
}

void RegisterHostCryptoBackend() noexcept
{
    gbx::api::security::RegisterCryptoBackend(&kHostCryptoBackend);
}

HostNorFlashPort::~HostNorFlashPort()
{
    Close();
}

foundation::Status HostNorFlashPort::Open(std::string_view stateDirPath) noexcept
{
    Close();
    if (const auto st = EnsureHostDirectory(stateDirPath); !st.is_ok())
    {
        return st;
    }
    std::array<char, kMaxPathBytes> path{};
    if (!BuildFlashPath(stateDirPath, path))
    {
        return foundation::StatusCode::PathTooLong;
    }
    const int fd = ::open(path.data(), O_RDWR | O_CREAT, 0644);
    if (fd < 0)
    {
        return foundation::StatusCode::InputOutputError;
    }
    struct stat st
    {
    };
    if (::fstat(fd, &st) != 0)
    {
        (void)::close(fd);
        return foundation::StatusCode::InputOutputError;
    }
    if (st.st_size != static_cast<off_t>(kPartitionBytes) && !FillErasedImage(fd, kPartitionBytes))
    {
        (void)::close(fd);
        return foundation::StatusCode::InputOutputError;
    }
    m_fd = fd;
    return foundation::Status::ok();
}

void HostNorFlashPort::Close() noexcept
{
    if (m_fd >= 0)
    {
        (void)::fsync(m_fd);
        (void)::close(m_fd);
        m_fd = -1;
    }
}

foundation::Status HostNorFlashPort::Flush() noexcept
{
    if (m_fd < 0)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    return (::fsync(m_fd) == 0) ? foundation::Status::ok()
                                : foundation::Status{foundation::StatusCode::InputOutputError};
}

foundation::Status HostNorFlashPort::ReadBytes(std::uint32_t offsetBytes,
                                               std::span<std::uint8_t> dst) noexcept
{
    if (m_fd < 0 || offsetBytes > kPartitionBytes || dst.size() > (kPartitionBytes - offsetBytes))
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::size_t done = 0U;
    while (done < dst.size())
    {
        const ssize_t n = ::pread(m_fd, dst.data() + done, dst.size() - done,
                                  static_cast<off_t>(offsetBytes + done));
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

foundation::Status HostNorFlashPort::ProgramBytes(std::uint32_t offsetBytes,
                                                  std::span<const std::uint8_t> src) noexcept
{
    if (m_fd < 0 || offsetBytes > kPartitionBytes || src.size() > (kPartitionBytes - offsetBytes))
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::array<std::uint8_t, 512U> chunk{};
    std::size_t done = 0U;
    while (done < src.size())
    {
        const std::size_t n =
            (src.size() - done < chunk.size()) ? (src.size() - done) : chunk.size();
        const auto curOff = static_cast<std::uint32_t>(offsetBytes + done);
        if (!ReadBytes(curOff, std::span<std::uint8_t>{chunk.data(), n}).is_ok())
        {
            return foundation::StatusCode::InputOutputError;
        }
        for (std::size_t i = 0U; i < n; ++i)
        {
            chunk[i] &= src[done + i];
        }
        std::size_t wr = 0U;
        while (wr < n)
        {
            const ssize_t res =
                ::pwrite(m_fd, chunk.data() + wr, n - wr, static_cast<off_t>(curOff + wr));
            if (res < 0 && errno == EINTR)
            {
                continue;
            }
            if (res <= 0)
            {
                return foundation::StatusCode::InputOutputError;
            }
            wr += static_cast<std::size_t>(res);
        }
        done += n;
    }
    return foundation::Status::ok();
}

foundation::Status HostNorFlashPort::EraseSector(std::uint32_t sectorIndex) noexcept
{
    const std::uint32_t sectorCount = kPartitionBytes / kSectorBytes;
    if (m_fd < 0 || sectorIndex >= sectorCount)
    {
        return foundation::StatusCode::OutOfRange;
    }
    std::array<std::uint8_t, kSectorBytes> erased{};
    erased.fill(0xFFU);
    const off_t off = static_cast<off_t>(sectorIndex * kSectorBytes);
    std::size_t done = 0U;
    while (done < erased.size())
    {
        const ssize_t n = ::pwrite(m_fd, erased.data() + done, erased.size() - done,
                                   off + static_cast<off_t>(done));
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

} // namespace gbx::simulator
