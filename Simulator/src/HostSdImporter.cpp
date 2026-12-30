/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostSdImporter.cpp
 *
 * POSIX directory walker importing regular host files into `/sd/` through
 * `VfsRouter` with zero heap STL allocations.
 */

#include "gbx/Simulator/HostSdImporter.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace gbx::simulator
{
namespace
{

constexpr std::uint64_t kMaxImportFileBytes = 2ULL * 1024ULL * 1024ULL;
constexpr int kMaxWalkDepth = 4;

bool CopySingleFile(const char* srcPath, const char* dstVfsPath,
                    system_image::TDeckStorageClock& sc) noexcept
{
    struct stat st
    {
    };
    if (::stat(srcPath, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 ||
        static_cast<std::uint64_t>(st.st_size) > kMaxImportFileBytes)
    {
        return false;
    }
    const auto caller = system_image::VfsStorageFileAdapter::SystemCaller();
    if (const auto existing = sc.Vfs().Stat(dstVfsPath, caller);
        existing.has_value() && existing->sizeBytes == static_cast<std::uint64_t>(st.st_size))
    {
        return false;
    }
    const int srcFd = ::open(srcPath, O_RDONLY);
    if (srcFd < 0)
    {
        return false;
    }
    const auto dstFd =
        sc.Vfs().Open(dstVfsPath, GBX_OPEN_WRITE | GBX_OPEN_CREATE | GBX_OPEN_TRUNCATE, caller);
    if (!dstFd.has_value())
    {
        (void)::close(srcFd);
        return false;
    }
    std::array<std::uint8_t, 4096U> chunk{};
    std::uint64_t offset = 0ULL;
    bool ok = true;
    for (;;)
    {
        const ssize_t n = ::read(srcFd, chunk.data(), chunk.size());
        if (n == 0)
        {
            break;
        }
        if (n < 0)
        {
            ok = false;
            break;
        }
        const auto w = sc.Vfs().Write(
            dstFd.value(), caller.processId, offset,
            std::span<const std::uint8_t>{chunk.data(), static_cast<std::size_t>(n)});
        if (!w.has_value())
        {
            ok = false;
            break;
        }
        offset += static_cast<std::uint64_t>(w.value());
    }
    (void)sc.Vfs().Close(dstFd.value(), caller.processId);
    (void)::close(srcFd);
    return ok;
}

void WalkDirectory(const char* srcDir, const char* dstVfsDir, int depth,
                   system_image::TDeckStorageClock& sc, std::size_t& imported) noexcept
{
    if (depth > kMaxWalkDepth)
    {
        return;
    }
    DIR* dir = ::opendir(srcDir);
    if (dir == nullptr)
    {
        return;
    }
    const auto caller = system_image::VfsStorageFileAdapter::SystemCaller();
    (void)sc.Vfs().Mkdir(dstVfsDir, caller);
    for (struct dirent* ent = ::readdir(dir); ent != nullptr; ent = ::readdir(dir))
    {
        const std::string_view name{ent->d_name};
        if (name.empty() || name[0U] == '.')
        {
            continue;
        }
        std::array<char, 256U> nextSrc{};
        std::array<char, 256U> nextDst{};
        const int n1 = std::snprintf(nextSrc.data(), nextSrc.size(), "%s/%s", srcDir, ent->d_name);
        const int n2 =
            std::snprintf(nextDst.data(), nextDst.size(), "%s/%s", dstVfsDir, ent->d_name);
        if (n1 <= 0 || n2 <= 0 || static_cast<std::size_t>(n1) >= nextSrc.size() ||
            static_cast<std::size_t>(n2) >= nextDst.size())
        {
            continue;
        }
        struct stat st
        {
        };
        if (::stat(nextSrc.data(), &st) != 0)
        {
            continue;
        }
        if (S_ISDIR(st.st_mode))
        {
            WalkDirectory(nextSrc.data(), nextDst.data(), depth + 1, sc, imported);
        }
        else if (S_ISREG(st.st_mode) && CopySingleFile(nextSrc.data(), nextDst.data(), sc))
        {
            ++imported;
        }
    }
    (void)::closedir(dir);
}

} // namespace

std::size_t ImportHostDirectoryToSd(std::string_view hostDir,
                                    system_image::TDeckStorageClock& storageClock) noexcept
{
    if (hostDir.empty())
    {
        return 0U;
    }
    std::array<char, 256U> root{};
    if (hostDir.size() >= root.size())
    {
        return 0U;
    }
    std::memcpy(root.data(), hostDir.data(), hostDir.size());
    root[hostDir.size()] = '\0';
    std::size_t imported = 0U;
    WalkDirectory(root.data(), "/sd", 0, storageClock, imported);
    return imported;
}

} // namespace gbx::simulator
