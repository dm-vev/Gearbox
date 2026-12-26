/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   StorageRuntime.cpp
 *
 * Unattached World1 storage runtime stubs for File, Directory, ScopedFileLock,
 * AtomicFileCommitter, and FileSystemWatcher. Validates paths and handles
 * locally before returning NotSupported when no kernel backend is attached.
 */

#include "gbx/Api/Storage/AdvisoryFileLock.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/FileSystemWatcher.hpp"

namespace gbx::api::storage
{

namespace
{

[[nodiscard]] foundation::Status Unattached() noexcept
{
    return foundation::Status{foundation::StatusCode::NotSupported};
}

[[nodiscard]] foundation::Status GateHandle(bool open) noexcept
{
    return open ? Unattached() : foundation::Status{foundation::StatusCode::InvalidHandle};
}

[[nodiscard]] foundation::Status GatePath(const Path& path) noexcept
{
    return path.empty() ? foundation::Status{foundation::StatusCode::InvalidArgument}
                        : Unattached();
}

} // namespace

// File unattached kernel call gates

foundation::Expected<File> File::open(const Path& filePath, const OpenOptions&) noexcept
{
    return foundation::unexpected(GatePath(filePath));
}

foundation::Expected<File::TempAtomicFile> File::create_temp_atomic(const Path& targetFinalPath,
                                                                    PermissionMask) noexcept
{
    if (targetFinalPath.empty() || !targetFinalPath.is_absolute() || targetFinalPath.is_root())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return foundation::unexpected(Unattached());
}

foundation::Expected<FileAttributes> File::stat_path(const Path& targetPath, bool) noexcept
{
    return foundation::unexpected(GatePath(targetPath));
}

foundation::Expected<std::size_t> File::read(std::span<std::uint8_t>) const noexcept
{
    return foundation::unexpected(GateHandle(is_open()));
}

foundation::Expected<std::size_t> File::write(std::span<const std::uint8_t>) const noexcept
{
    return foundation::unexpected(GateHandle(is_open()));
}

foundation::Expected<std::size_t> File::read_at(std::uint64_t,
                                                std::span<std::uint8_t>) const noexcept
{
    return foundation::unexpected(GateHandle(is_open()));
}

foundation::Expected<std::size_t> File::write_at(std::uint64_t,
                                                 std::span<const std::uint8_t>) const noexcept
{
    return foundation::unexpected(GateHandle(is_open()));
}

foundation::Expected<std::size_t>
File::read_vectored(std::span<const foundation::ScatterBuffer>) const noexcept
{
    return foundation::unexpected(GateHandle(is_open()));
}

foundation::Expected<std::size_t>
File::write_vectored(std::span<const foundation::ConstScatterBuffer>) const noexcept
{
    return foundation::unexpected(GateHandle(is_open()));
}

foundation::Expected<std::uint64_t> File::seek(std::int64_t, SeekOrigin) const noexcept
{
    return foundation::unexpected(GateHandle(is_open()));
}

foundation::Expected<FileAttributes> File::attributes() const noexcept
{
    return foundation::unexpected(GateHandle(is_open()));
}

foundation::Status File::set_attributes(const AttributeUpdateRequest&) const noexcept
{
    return GateHandle(is_open());
}

foundation::Status File::truncate(std::uint64_t) const noexcept
{
    return GateHandle(is_open());
}

foundation::Status File::sync_data() const noexcept
{
    return GateHandle(is_open());
}

foundation::Status File::sync_all() const noexcept
{
    return GateHandle(is_open());
}

foundation::Expected<std::size_t> File::device_control(DeviceControlCommand,
                                                       std::span<const std::uint8_t>,
                                                       std::span<std::uint8_t>) const noexcept
{
    return foundation::unexpected(GateHandle(is_open()));
}

foundation::Status File::try_sync_nonblocking_raw(system::BorrowedHandle openFile, bool) noexcept
{
    return GateHandle(openFile.is_valid());
}

// Directory unattached kernel call gates

foundation::Expected<Directory> Directory::open(const Path& directoryPath) noexcept
{
    return foundation::unexpected(GatePath(directoryPath));
}

foundation::Status Directory::create_directory(const Path& directoryPath, PermissionMask) noexcept
{
    return GatePath(directoryPath);
}

foundation::Status Directory::remove_file(const Path& filePath) noexcept
{
    return GatePath(filePath);
}

foundation::Status Directory::remove_empty_directory(const Path& directoryPath) noexcept
{
    return GatePath(directoryPath);
}

foundation::Status Directory::rename(const Path& sourcePath, const Path& destinationPath) noexcept
{
    return (sourcePath.empty() || destinationPath.empty())
               ? foundation::Status{foundation::StatusCode::InvalidArgument}
               : Unattached();
}

foundation::Status Directory::sync_directory(const Path& directoryPath) noexcept
{
    return GatePath(directoryPath);
}

foundation::Expected<std::size_t>
Directory::read_directory_batch_raw(system::BorrowedHandle dirHandle, std::uint64_t,
                                    std::span<DirectoryEntry>, std::uint64_t&, bool&) noexcept
{
    return foundation::unexpected(GateHandle(dirHandle.is_valid()));
}

foundation::Expected<std::size_t>
Directory::try_read_directory_batch_nonblocking_raw(system::BorrowedHandle dirHandle, std::uint64_t,
                                                    std::span<DirectoryEntry>, std::uint64_t&,
                                                    bool&) noexcept
{
    return foundation::unexpected(GateHandle(dirHandle.is_valid()));
}

// ScopedFileLock / AtomicFileCommitter / FileSystemWatcher

foundation::Status ScopedFileLock::apply_advisory_lock_raw(system::BorrowedHandle openFile,
                                                           LockMode, FileLockRange, bool,
                                                           foundation::Deadline) noexcept
{
    return GateHandle(openFile.is_valid());
}

foundation::Status ScopedFileLock::release_advisory_lock_raw(system::BorrowedHandle openFile,
                                                             FileLockRange) noexcept
{
    return GateHandle(openFile.is_valid());
}

foundation::Status AtomicFileCommitter::atomic_rename_raw(const Path&, const Path&) noexcept
{
    return Unattached();
}

foundation::Status AtomicFileCommitter::try_atomic_rename_nonblocking_raw(const Path&,
                                                                          const Path&) noexcept
{
    return Unattached();
}

foundation::Status AtomicFileCommitter::unlink_temp_file_raw(const Path&) noexcept
{
    return Unattached();
}

foundation::Status AtomicFileCommitter::sync_parent_directory_raw(const Path&) noexcept
{
    return Unattached();
}

foundation::Status
AtomicFileCommitter::try_sync_parent_directory_nonblocking_raw(const Path&) noexcept
{
    return Unattached();
}

foundation::Expected<FileSystemWatcher> FileSystemWatcher::create() noexcept
{
    return foundation::unexpected(Unattached());
}

foundation::Expected<WatchSubscriptionId>
FileSystemWatcher::watch_directory(const Path& directoryPath, WatchEventMask) const noexcept
{
    if (!is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    return foundation::unexpected(GatePath(directoryPath));
}

foundation::Status FileSystemWatcher::unwatch(WatchSubscriptionId) const noexcept
{
    return GateHandle(is_valid());
}

foundation::Expected<std::size_t>
FileSystemWatcher::read_events(std::span<FileSystemWatchEvent>, foundation::Deadline) const noexcept
{
    return foundation::unexpected(GateHandle(is_valid()));
}

} // namespace gbx::api::storage
