#pragma once

#include <cstddef>
#include <string_view>

#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/VirtualFileSystem/VfsTypes.h"

namespace gbx::kernel::virtual_file_system
{

// Canonicalizes absolute UTF-8 paths and rejects root traversal or oversized inputs.
class PathNormalizer
{
public:
    static constexpr std::size_t kMaxPathBytes = GBX_VFS_MAX_PATH_BYTES;
    static constexpr std::size_t kMaxNameBytes = GBX_VFS_MAX_NAME_BYTES;
    static constexpr std::size_t kMaxComponents = 24U;

    using CanonicalPath = foundation::StaticString<kMaxPathBytes - 1U>;

    [[nodiscard]] static foundation::Status Normalize(std::string_view rawPath,
                                                      CanonicalPath& outPath) noexcept;

    [[nodiscard]] static bool IsPathPrefix(std::string_view prefix,
                                           std::string_view canonicalPath) noexcept;

    [[nodiscard]] static std::string_view StripMountPrefix(std::string_view mountPath,
                                                           std::string_view canonicalPath) noexcept;

private:
    [[nodiscard]] static bool IsValidUtf8(std::string_view text) noexcept;
};

} // namespace gbx::kernel::virtual_file_system
