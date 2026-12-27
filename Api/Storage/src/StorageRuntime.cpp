/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   StorageRuntime.cpp
 *
 * World1 storage runtime dispatching File, Directory, ScopedFileLock,
 * AtomicFileCommitter, and FileSystemWatcher operations through registered
 * SystemRuntimeHooks (returning NotSupported when unattached).
 */

#include "gbx/Api/Storage/AdvisoryFileLock.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/FileSystemWatcher.hpp"
#include "gbx/Api/System/SystemRuntimeHooks.hpp"

namespace gbx::api::storage
{
namespace
{
using foundation::Deadline;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;
using system::Hi32;
using system::HookDeadlineNs;
using system::HookPtr;
using system::InvokeSyscallFrame;
using system::InvokeSyscallHandle;
using system::InvokeSyscallOnHandle;
using system::InvokeSyscallU64;
using system::Lo32;
using system::RawHandleValue;
namespace op = system::syscall_op;

Expected<std::size_t> VfsIo(bool open, std::uint32_t code, std::uint32_t flags, RawHandleValue raw,
                            std::uintptr_t buf, std::size_t len, std::uint64_t off = 0ULL) noexcept
{
    if (!open)
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    std::uintptr_t n = 0U;
    const Status st = InvokeSyscallFrame(code, flags, raw, buf, len, Lo32(off), Hi32(off), 0U, &n);
    return st.is_ok() ? Expected<std::size_t>{n} : unexpected(st);
}
Status VfsPath(std::uint32_t code, std::uint32_t flags, const Path& p,
               std::uintptr_t a1 = 0U) noexcept
{
    return p.empty() ? Status{StatusCode::InvalidArgument}
                     : InvokeSyscallFrame(code, flags, HookPtr(&p), a1);
}
Status VfsPair(const Path& src, const Path& dst, std::uint32_t flags) noexcept
{
    return (src.empty() || dst.empty())
               ? Status{StatusCode::InvalidArgument}
               : InvokeSyscallFrame(op::kVfsRename, flags, HookPtr(&src), HookPtr(&dst));
}
Expected<FileAttributes> VfsStat(bool valid, std::uint32_t flags, std::uintptr_t target) noexcept
{
    if (!valid)
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    FileAttributes attrs{};
    const Status st = InvokeSyscallFrame(op::kVfsStat, flags, target, HookPtr(&attrs));
    return st.is_ok() ? Expected<FileAttributes>{attrs} : unexpected(st);
}
Expected<std::size_t> DirBatch(system::BorrowedHandle h, std::uint64_t cookie,
                               std::span<DirectoryEntry> out, std::uint64_t& next, bool& eof,
                               std::uint32_t flags) noexcept
{
    if (!h.is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    system::DirectoryBatchSyscallOut meta{cookie, false};
    std::uintptr_t n = 0U;
    const Status st =
        InvokeSyscallFrame(op::kVfsReadDirectory, flags, h.raw_value(), Lo32(cookie), Hi32(cookie),
                           HookPtr(out.data()), out.size(), HookPtr(&meta), &n);
    if (!st.is_ok())
    {
        return unexpected(st);
    }
    next = meta.nextCookie;
    eof = meta.reachedEnd;
    return static_cast<std::size_t>(n);
}
} // namespace

Expected<File> File::open(const Path& file_path, const OpenOptions& options) noexcept
{
    if (file_path.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    const auto raw = InvokeSyscallHandle(op::kVfsOpen, 0U, HookPtr(&file_path), HookPtr(&options));
    return raw ? Expected<File>{File{
                     system::DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(raw.value()))}}
               : unexpected(raw.error());
}
Expected<File::TempAtomicFile> File::create_temp_atomic(const Path& target_final_path,
                                                        PermissionMask permissions) noexcept
{
    if (target_final_path.empty() || !target_final_path.is_absolute() ||
        target_final_path.is_root())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    Path tmp{};
    const auto raw = InvokeSyscallHandle(op::kVfsOpen, 1U, HookPtr(&target_final_path),
                                         permissions.bits(), HookPtr(&tmp));
    return raw ? Expected<TempAtomicFile>{TempAtomicFile{
                     File{system::DescriptorHandle::adopt_raw(
                         static_cast<RawHandleValue>(raw.value()))},
                     tmp, target_final_path}}
               : unexpected(raw.error());
}
Expected<FileAttributes> File::stat_path(const Path& target_path, bool follow_symlinks) noexcept
{
    if (target_path.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    return VfsStat(true, follow_symlinks ? 1U : 0U, HookPtr(&target_path));
}
Expected<std::size_t> File::read(std::span<std::uint8_t> destination) const noexcept
{
    return VfsIo(is_open(), op::kVfsReadv, 0U, handle_.raw_value(), HookPtr(destination.data()),
                 destination.size());
}
Expected<std::size_t> File::write(std::span<const std::uint8_t> source) const noexcept
{
    return VfsIo(is_open(), op::kVfsWritev, 0U, handle_.raw_value(), HookPtr(source.data()),
                 source.size());
}
Expected<std::size_t> File::read_at(std::uint64_t offset_bytes,
                                    std::span<std::uint8_t> destination) const noexcept
{
    return VfsIo(is_open(), op::kVfsReadv, 1U, handle_.raw_value(), HookPtr(destination.data()),
                 destination.size(), offset_bytes);
}
Expected<std::size_t> File::write_at(std::uint64_t offset_bytes,
                                     std::span<const std::uint8_t> source) const noexcept
{
    return VfsIo(is_open(), op::kVfsWritev, 1U, handle_.raw_value(), HookPtr(source.data()),
                 source.size(), offset_bytes);
}
Expected<std::size_t>
File::read_vectored(std::span<const foundation::ScatterBuffer> segments) const noexcept
{
    return VfsIo(is_open(), op::kVfsReadv, 2U, handle_.raw_value(), HookPtr(segments.data()),
                 segments.size());
}
Expected<std::size_t>
File::write_vectored(std::span<const foundation::ConstScatterBuffer> segments) const noexcept
{
    return VfsIo(is_open(), op::kVfsWritev, 2U, handle_.raw_value(), HookPtr(segments.data()),
                 segments.size());
}
Expected<std::uint64_t> File::seek(std::int64_t offset_delta, SeekOrigin origin) const noexcept
{
    const auto bits = static_cast<std::uint64_t>(offset_delta);
    return InvokeSyscallU64(is_open(), op::kVfsSeek, static_cast<std::uint32_t>(origin),
                            handle_.raw_value(), Lo32(bits), Hi32(bits));
}
Expected<FileAttributes> File::attributes() const noexcept
{
    return VfsStat(is_open(), 2U, handle_.raw_value());
}
Status File::set_attributes(const AttributeUpdateRequest& request) const noexcept
{
    return InvokeSyscallOnHandle(is_open(), op::kVfsStat, 3U, handle_.raw_value(),
                                 HookPtr(&request));
}
Status File::truncate(std::uint64_t new_size_bytes) const noexcept
{
    return InvokeSyscallOnHandle(is_open(), op::kVfsIoctl, 1U, handle_.raw_value(),
                                 Lo32(new_size_bytes), Hi32(new_size_bytes));
}
Status File::sync_data() const noexcept
{
    return InvokeSyscallOnHandle(is_open(), op::kVfsSync, 0U, handle_.raw_value());
}
Status File::sync_all() const noexcept
{
    return InvokeSyscallOnHandle(is_open(), op::kVfsSync, 1U, handle_.raw_value());
}
Expected<std::size_t> File::device_control(DeviceControlCommand command,
                                           std::span<const std::uint8_t> input_bytes,
                                           std::span<std::uint8_t> output_bytes) const noexcept
{
    if (!is_open())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    std::uintptr_t n = 0U;
    const Status st = InvokeSyscallFrame(op::kVfsIoctl, 0U, handle_.raw_value(), command.raw(),
                                         HookPtr(input_bytes.data()), input_bytes.size(),
                                         HookPtr(output_bytes.data()), output_bytes.size(), &n);
    return st.is_ok() ? Expected<std::size_t>{n} : unexpected(st);
}
Status File::try_sync_nonblocking_raw(system::BorrowedHandle open_file,
                                      bool include_metadata) noexcept
{
    return InvokeSyscallOnHandle(open_file.is_valid(), op::kVfsSync, include_metadata ? 3U : 2U,
                                 open_file.raw_value());
}
Expected<Directory> Directory::open(const Path& directory_path) noexcept
{
    if (directory_path.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    const auto raw = InvokeSyscallHandle(op::kVfsOpen, 2U, HookPtr(&directory_path));
    return raw ? Expected<Directory>{Directory{
                     system::DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(raw.value())),
                     directory_path}}
               : unexpected(raw.error());
}
Status Directory::create_directory(const Path& directory_path, PermissionMask permissions) noexcept
{
    return VfsPath(op::kVfsCreateDirectory, 0U, directory_path, permissions.bits());
}
Status Directory::remove_file(const Path& file_path) noexcept
{
    return VfsPath(op::kVfsUnlink, 0U, file_path);
}
Status Directory::remove_empty_directory(const Path& directory_path) noexcept
{
    return VfsPath(op::kVfsUnlink, 1U, directory_path);
}
Status Directory::rename(const Path& source_path, const Path& destination_path) noexcept
{
    return VfsPair(source_path, destination_path, 0U);
}
Status Directory::sync_directory(const Path& directory_path) noexcept
{
    return VfsPath(op::kVfsSync, 4U, directory_path);
}
Expected<std::size_t> Directory::read_directory_batch_raw(system::BorrowedHandle dir_handle,
                                                          std::uint64_t resume_cookie,
                                                          std::span<DirectoryEntry> out_entries,
                                                          std::uint64_t& out_next_cookie,
                                                          bool& out_reached_end) noexcept
{
    return DirBatch(dir_handle, resume_cookie, out_entries, out_next_cookie, out_reached_end, 0U);
}
Expected<std::size_t> Directory::try_read_directory_batch_nonblocking_raw(
    system::BorrowedHandle dir_handle, std::uint64_t resume_cookie,
    std::span<DirectoryEntry> out_entries, std::uint64_t& out_next_cookie,
    bool& out_reached_end) noexcept
{
    return DirBatch(dir_handle, resume_cookie, out_entries, out_next_cookie, out_reached_end, 1U);
}
Status ScopedFileLock::apply_advisory_lock_raw(system::BorrowedHandle open_file,
                                               LockMode requested_mode, FileLockRange byte_range,
                                               bool non_blocking, Deadline deadline) noexcept
{
    if (!open_file.is_valid())
    {
        return Status{StatusCode::InvalidHandle};
    }
    const std::uint64_t ns = HookDeadlineNs(deadline);
    return InvokeSyscallFrame(op::kVfsAdvisoryLock, non_blocking ? 1U : 0U, open_file.raw_value(),
                              static_cast<std::uintptr_t>(requested_mode), HookPtr(&byte_range),
                              Lo32(ns), Hi32(ns));
}
Status ScopedFileLock::release_advisory_lock_raw(system::BorrowedHandle open_file,
                                                 FileLockRange byte_range) noexcept
{
    return InvokeSyscallOnHandle(open_file.is_valid(), op::kVfsAdvisoryLock, 2U,
                                 open_file.raw_value(), HookPtr(&byte_range));
}
Status AtomicFileCommitter::atomic_rename_raw(const Path& temp_source,
                                              const Path& final_target) noexcept
{
    return VfsPair(temp_source, final_target, 0U);
}
Status AtomicFileCommitter::try_atomic_rename_nonblocking_raw(const Path& temp_source,
                                                              const Path& final_target) noexcept
{
    return VfsPair(temp_source, final_target, 1U);
}
Status AtomicFileCommitter::unlink_temp_file_raw(const Path& temp_source) noexcept
{
    return VfsPath(op::kVfsUnlink, 0U, temp_source);
}
Status AtomicFileCommitter::sync_parent_directory_raw(const Path& parent_directory) noexcept
{
    return VfsPath(op::kVfsSync, 4U, parent_directory);
}
Status AtomicFileCommitter::try_sync_parent_directory_nonblocking_raw(
    const Path& parent_directory) noexcept
{
    return VfsPath(op::kVfsSync, 5U, parent_directory);
}
Expected<FileSystemWatcher> FileSystemWatcher::create() noexcept
{
    const auto raw = InvokeSyscallHandle(op::kVfsWatchCreate);
    return raw ? Expected<FileSystemWatcher>{FileSystemWatcher{
                     system::DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(raw.value()))}}
               : unexpected(raw.error());
}
Expected<WatchSubscriptionId>
FileSystemWatcher::watch_directory(const Path& directory_path,
                                   WatchEventMask event_mask) const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    if (directory_path.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    std::uintptr_t subId = 0U;
    const Status st =
        InvokeSyscallFrame(op::kVfsWatchCreate, 1U, handle_.raw_value(), HookPtr(&directory_path),
                           event_mask.bits(), 0U, 0U, 0U, &subId);
    return st.is_ok() ? Expected<WatchSubscriptionId>{WatchSubscriptionId{
                            static_cast<std::uint32_t>(subId)}}
                      : unexpected(st);
}
Status FileSystemWatcher::unwatch(WatchSubscriptionId subscription_id) const noexcept
{
    return InvokeSyscallOnHandle(is_valid(), op::kVfsWatchCreate, 2U, handle_.raw_value(),
                                 subscription_id.raw());
}
Expected<std::size_t> FileSystemWatcher::read_events(std::span<FileSystemWatchEvent> out_events,
                                                     Deadline deadline) const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    const std::uint64_t ns = HookDeadlineNs(deadline);
    std::uintptr_t n = 0U;
    const Status st =
        InvokeSyscallFrame(op::kVfsWatchCreate, 3U, handle_.raw_value(), HookPtr(out_events.data()),
                           out_events.size(), Lo32(ns), Hi32(ns), 0U, &n);
    return st.is_ok() ? Expected<std::size_t>{n} : unexpected(st);
}
} // namespace gbx::api::storage
