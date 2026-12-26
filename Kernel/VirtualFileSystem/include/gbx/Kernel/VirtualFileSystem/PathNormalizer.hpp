/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (VirtualFileSystem)
 * Module: GbxKernelVfs
 * File:   PathNormalizer.hpp
 *
 * Declares PathNormalizer, which canonicalizes absolute UTF-8 VFS paths,
 * collapses '.' and '..', and rejects root traversal, NUL bytes, or oversized
 * inputs. Stateless and zero-allocation.
 */

#pragma once

#include <cstddef>
#include <string_view>

#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"

namespace gbx::kernel::virtual_file_system
{

/// Canonicalizes absolute UTF-8 paths and rejects root traversal or oversized inputs.
class PathNormalizer
{
public:
    static constexpr std::size_t kMaxPathBytes = GBX_VFS_MAX_PATH_BYTES;
    static constexpr std::size_t kMaxNameBytes = GBX_VFS_MAX_NAME_BYTES;
    static constexpr std::size_t kMaxComponents = 24U;

    using CanonicalPath = foundation::StaticString<kMaxPathBytes - 1U>;

    /// Validates UTF-8 and canonicalizes rawPath into outPath without trailing slashes.
    [[nodiscard]] static foundation::Status Normalize(std::string_view rawPath,
                                                      CanonicalPath& outPath) noexcept;

    /// Returns true if prefix matches canonicalPath on a '/' component boundary.
    [[nodiscard]] static bool IsPathPrefix(std::string_view prefix,
                                           std::string_view canonicalPath) noexcept;

    /// Removes mountPath from canonicalPath, returning "/" on exact match.
    [[nodiscard]] static std::string_view StripMountPrefix(std::string_view mountPath,
                                                           std::string_view canonicalPath) noexcept;

private:
    [[nodiscard]] static bool IsValidUtf8(std::string_view text) noexcept;
};

} // namespace gbx::kernel::virtual_file_system
