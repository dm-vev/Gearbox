/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   KeymasterVfsHooks.hpp
 *
 * Header-only adapter wiring `KeymasterStore::SetStorageHooks()` to the real
 * Layer 2 VFS (`Api/Storage`: `/flash/sys/keymaster.bin`,
 * `/flash/config/vault_verifiers.bin`, `/sd/sys/vault.enc`, `/sd/sys/cache/`).
 */

#pragma once

#include <array>

#include "gbx/Api/Storage/Directory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Environment/SecurityVaultService/KeymasterStore.hpp"

namespace gbx::environment::security_vault_service
{
namespace vfs_hooks_detail
{

[[nodiscard]] inline foundation::Status WriteFile(void*, std::string_view path,
                                                  std::span<const std::uint8_t> data) noexcept
{
    const auto parsed = api::storage::Path::parse_normalized(path);
    if (!parsed.has_value())
    {
        return parsed.error();
    }
    auto file = api::storage::File::open(parsed.value(),
                                         api::storage::OpenOptions::write_create_truncate());
    if (!file.has_value())
    {
        return file.error();
    }
    foundation::Status st = file.value().write_all_at(0ULL, data);
    if (st.is_ok())
    {
        st = file.value().sync_all();
    }
    const foundation::Status closeSt = file.value().close();
    return st.is_ok() ? closeSt : st;
}

[[nodiscard]] inline foundation::Expected<std::size_t>
ReadFile(void*, std::string_view path, std::span<std::uint8_t> dst) noexcept
{
    const auto parsed = api::storage::Path::parse_normalized(path);
    if (!parsed.has_value())
    {
        return foundation::unexpected(parsed.error());
    }
    auto file = api::storage::File::open(parsed.value(), api::storage::OpenOptions::read_only());
    if (!file.has_value())
    {
        return foundation::unexpected(file.error());
    }
    const auto attr = file.value().attributes();
    const std::uint64_t size = attr.has_value() ? attr.value().size_bytes : 0ULL;
    if (size == 0ULL || size > dst.size())
    {
        (void)file.value().close();
        return foundation::unexpected(
            foundation::Status{size == 0ULL ? foundation::StatusCode::CheckpointCorrupt
                                            : foundation::StatusCode::BufferTooSmall});
    }
    const auto target = dst.subspan(0U, static_cast<std::size_t>(size));
    const auto readRes = file.value().read_at(0ULL, target);
    (void)file.value().close();
    if (!readRes.has_value())
    {
        return foundation::unexpected(readRes.error());
    }
    return (readRes.value() == target.size())
               ? foundation::Expected<std::size_t>{readRes.value()}
               : foundation::Expected<std::size_t>{foundation::unexpected(
                     foundation::Status{foundation::StatusCode::CheckpointCorrupt})};
}

[[nodiscard]] inline foundation::Status ScrubFile(void*, std::string_view path) noexcept
{
    const auto parsed = api::storage::Path::parse_normalized(path);
    if (!parsed.has_value())
    {
        return parsed.error();
    }
    auto opened = api::storage::File::open(parsed.value(),
                                           api::storage::OpenOptions{}.read(true).write(true));
    if (opened.has_value())
    {
        const auto attr = opened.value().attributes();
        const std::uint64_t total = attr.has_value() ? attr.value().size_bytes : 0ULL;
        std::array<std::uint8_t, 256U> zeros{};
        for (std::uint64_t off = 0ULL; off < total;)
        {
            const std::size_t step = static_cast<std::size_t>(
                (total - off < zeros.size()) ? (total - off) : zeros.size());
            if (!opened.value().write_all_at(off, {zeros.data(), step}).is_ok())
            {
                break;
            }
            off += step;
        }
        (void)opened.value().sync_all();
        (void)opened.value().close();
    }
    return api::storage::Directory::remove_file(parsed.value());
}

inline void PurgeRecursiveBounded(std::string_view dirPath, std::uint8_t depth) noexcept
{
    const auto parsed = api::storage::Path::parse_normalized(dirPath);
    if (!parsed.has_value())
    {
        return;
    }
    auto dir = api::storage::Directory::open(parsed.value());
    if (!dir.has_value())
    {
        return;
    }
    for (const api::storage::DirectoryEntry& entry : dir.value())
    {
        const auto child = parsed.value().join(entry.name());
        if (!child.has_value())
        {
            continue;
        }
        if (entry.is_directory())
        {
            if (depth > 0U)
            {
                PurgeRecursiveBounded(child.value().view(), static_cast<std::uint8_t>(depth - 1U));
            }
            (void)api::storage::Directory::remove_empty_directory(child.value());
        }
        else
        {
            (void)ScrubFile(nullptr, child.value().view());
        }
    }
}

[[nodiscard]] inline foundation::Status PurgeDir(void*, std::string_view dirPath) noexcept
{
    PurgeRecursiveBounded(dirPath, 2U);
    return foundation::Status::ok();
}

} // namespace vfs_hooks_detail

/// @brief Connects a `KeymasterStore` instance to the live `Api/Storage` VFS backend.
inline void BindKeymasterVfsHooks(KeymasterStore& store) noexcept
{
    store.SetStorageHooks(KeymasterStorageHooks{
        nullptr,
        &vfs_hooks_detail::WriteFile,
        &vfs_hooks_detail::ReadFile,
        &vfs_hooks_detail::ScrubFile,
        &vfs_hooks_detail::PurgeDir,
    });
}

} // namespace gbx::environment::security_vault_service
