// Layer: Verification — synthetic two-segment executable for host loader tests.
#pragma once
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Kernel/Abi/Architecture/Xtensa/XtensaIsa.h"
#include "gbx/Kernel/Abi/BinaryFormat/Elf32.h"
#include "gbx/Kernel/ImageLoader/PackageVerifier.hpp"
#include <array>
#include <cstring>
#include <span>

namespace gbx::test_wave3
{
inline std::size_t BuildValidGbxPackage(std::span<std::uint8_t> outBuf,
                                        GbxCapabilityMask mask = GBX_CAP_VFS_READ |
                                                                 GBX_CAP_IPC_ENDPOINT_CONNECT,
                                        std::uint16_t machine = GBX_ELF_MACHINE_XTENSA) noexcept
{
    constexpr std::size_t kElfSize = 0x2200U;
    std::array<std::uint8_t, kElfSize> elf{};
    GbxElf32Header eh{};
    std::memcpy(eh.ident,
                "\x7f"
                "ELF\x01\x01\x01",
                7U);
    eh.type = GBX_ELF_TYPE_DYN;
    eh.machine = machine;
    eh.version = 1U;
    eh.entry = 0x1020U;
    eh.phoff = eh.ehsize = sizeof(eh);
    eh.phentsize = sizeof(GbxElf32ProgramHeader);
    eh.phnum = 2U;
    const GbxElf32ProgramHeader phText{
        GBX_ELF_PT_LOAD, 0x1000U, 0x1000U, 0x1000U, 0x100U, 0x100U, GBX_ELF_PF_R | GBX_ELF_PF_X,
        0x1000U};
    const GbxElf32ProgramHeader phData{
        GBX_ELF_PT_LOAD, 0x2000U, 0x2000U, 0x2000U, 0x80U, 0x100U, GBX_ELF_PF_R | GBX_ELF_PF_W,
        0x1000U};
    std::memcpy(elf.data(), &eh, sizeof(eh));
    std::memcpy(elf.data() + eh.phoff, &phText, sizeof(phText));
    std::memcpy(elf.data() + eh.phoff + sizeof(phText), &phData, sizeof(phData));
    GbxPackageHeader pkg{};
    pkg.magic = GBX_PACKAGE_MAGIC;
    pkg.format_version = GBX_PACKAGE_FORMAT_VERSION;
    pkg.target_elf_machine = machine;
    pkg.min_kernel_abi =
        GbxAbiVersion{GBX_ABI_VERSION_MAJOR, GBX_ABI_VERSION_MINOR, GBX_ABI_VERSION_PATCH, 0U};
    pkg.content_hash64 = 0xCAFEBABEULL;
    pkg.elf_offset = static_cast<std::uint32_t>(sizeof(GbxPackageHeader));
    pkg.elf_size = static_cast<std::uint32_t>(kElfSize);
    pkg.manifest.struct_size = sizeof(GbxExecutableImageManifest);
    std::memcpy(pkg.manifest.image_identifier, "notes", 6U);
    pkg.manifest.main_stack_bytes = 8192U;
    pkg.manifest.user_heap_quota_bytes = 65536U;
    pkg.manifest.capabilities.struct_size = sizeof(GbxCapabilityProfile);
    pkg.manifest.capabilities.mask = mask;
    pkg.payload_crc32 = foundation::Crc32::Compute(elf);
    pkg.header_crc32 = kernel::loader::PackageVerifier::ComputeHeaderCrc32(pkg);
    std::memcpy(outBuf.data(), &pkg, sizeof(pkg));
    std::memcpy(outBuf.data() + sizeof(pkg), elf.data(), kElfSize);
    return sizeof(pkg) + kElfSize;
}

} // namespace gbx::test_wave3
