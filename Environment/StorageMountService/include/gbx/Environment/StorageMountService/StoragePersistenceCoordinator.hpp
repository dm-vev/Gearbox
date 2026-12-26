/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment (World1 System Services)
 * Module: GbxEnvironment (StorageMountService)
 * File:   StoragePersistenceCoordinator.hpp
 *
 * Dual-tier persistent storage coordinator routing system configuration,
 * wall-clock state, and logs to internal flash (`/flash`) while managing
 * removable microSD (`/sd`) lifecycle, safe eject, and graceful SD-absent boot.
 *
 * Invariants:
 *   - Strict Layer 3 isolation: zero Kernel/, Hardware/, or Devices/ includes.
 *   - `/flash` remains fully operational when microSD is absent, ejected, or read-only.
 *   - All `/sd` writes acquire and release `StorageMountBroker` dirty-writer handles
 *     and automatically degrade to read-only after consecutive media write faults.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Environment/StorageMountService/StorageMountBroker.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::storage_mount_service
{

struct StorageVolumeGeometry
{
    std::uint64_t totalBytes{0ULL};
    std::uint64_t freeBytes{0ULL};
    std::uint32_t blockSizeBytes{512U};
    std::uint32_t mediaGeneration{0U};
};

/// @brief Layer 3 file I/O adapter implemented by the host or VFS runtime bridge.
class IStorageFileAdapter
{
public:
    virtual ~IStorageFileAdapter() = default;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadFile(std::string_view absolutePath, std::span<std::uint8_t> outBuffer) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    WriteFileAtomic(std::string_view absolutePath, std::span<const std::uint8_t> data) noexcept = 0;

    [[nodiscard]] virtual foundation::Status DeleteFile(std::string_view absolutePath) noexcept = 0;
    [[nodiscard]] virtual bool FileExists(std::string_view absolutePath) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    MakeDirectory(std::string_view absolutePath) noexcept = 0;
    [[nodiscard]] virtual foundation::Status SyncVolume(std::string_view mountRoot) noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<StorageVolumeGeometry>
    QueryVolumeGeometry(std::string_view mountRoot) noexcept = 0;
};

/// @brief Coordinates crash-safe `/flash` and hot-pluggable `/sd` persistence for OS services.
class StoragePersistenceCoordinator
{
public:
    static constexpr std::string_view kFlashRoot = "/flash";
    static constexpr std::string_view kSdRoot = "/sd";
    static constexpr std::size_t kMaxFullPathBytes = 127U;

    explicit StoragePersistenceCoordinator(IStorageFileAdapter& fileAdapter,
                                           StorageMountConfig sdConfig = {}) noexcept;

    StoragePersistenceCoordinator(const StoragePersistenceCoordinator&) = delete;
    StoragePersistenceCoordinator& operator=(const StoragePersistenceCoordinator&) = delete;

    [[nodiscard]] foundation::Status InitializeFlashTier() noexcept;
    [[nodiscard]] foundation::Status MountSdCard(bool readOnly = false) noexcept;
    [[nodiscard]] foundation::Status BeginSafeSdEject() noexcept;
    [[nodiscard]] foundation::Status CompleteSafeSdEject() noexcept;
    [[nodiscard]] foundation::Status NotifySdSurpriseRemoval() noexcept;

    [[nodiscard]] foundation::Status WriteFlashAtomic(std::string_view relativePath,
                                                      std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    ReadFlash(std::string_view relativePath, std::span<std::uint8_t> outBuffer) noexcept;
    [[nodiscard]] foundation::Status DeleteFlash(std::string_view relativePath) noexcept;
    [[nodiscard]] bool FlashFileExists(std::string_view relativePath) noexcept;
    [[nodiscard]] foundation::Status EnsureFlashDirectory(std::string_view relativePath) noexcept;

    [[nodiscard]] foundation::Status WriteSdAtomic(std::string_view relativePath,
                                                   std::span<const std::uint8_t> data) noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    ReadSd(std::string_view relativePath, std::span<std::uint8_t> outBuffer) noexcept;
    [[nodiscard]] foundation::Status DeleteSd(std::string_view relativePath) noexcept;
    [[nodiscard]] bool SdFileExists(std::string_view relativePath) noexcept;
    [[nodiscard]] foundation::Status EnsureSdDirectory(std::string_view relativePath) noexcept;

    [[nodiscard]] foundation::Status SyncAllMounted() noexcept;

    [[nodiscard]] bool IsFlashReady() const noexcept { return m_flashReady; }
    [[nodiscard]] bool IsSdMounted() const noexcept { return m_sdBroker.IsMounted(); }
    [[nodiscard]] bool CanWriteSd() const noexcept { return m_sdBroker.CanWrite(); }
    [[nodiscard]] VolumeSnapshot SdSnapshot() const noexcept { return m_sdBroker.Snapshot(); }
    [[nodiscard]] const StorageVolumeGeometry& FlashGeometry() const noexcept
    {
        return m_flashGeometry;
    }

private:
    [[nodiscard]] static bool
    BuildFullPath(std::string_view root, std::string_view relativePath,
                  foundation::StaticString<kMaxFullPathBytes>& outPath) noexcept;
    [[nodiscard]] foundation::Status RefreshSdFreeSpace() noexcept;

    IStorageFileAdapter& m_adapter;
    StorageMountBroker m_sdBroker;
    StorageVolumeGeometry m_flashGeometry{};
    bool m_flashReady{false};
};

} // namespace gbx::environment::storage_mount_service
