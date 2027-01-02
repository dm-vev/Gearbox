// Layer 1 — translate link-time addresses using each PT_LOAD's actual placement.
#pragma once
#include "gbx/Kernel/ImageLoader/GbxImageLoader.hpp"

namespace gbx::kernel::loader
{
struct ImageSegment
{
    ValidatedSegmentInfo info{};
    std::uint8_t* bytes{};
    std::uintptr_t address{};
    std::size_t pages{};
};
[[nodiscard]] foundation::Status
RelocateImage(std::span<const std::uint8_t> elf, std::span<const ImageSegment> segments,
              const architecture::IBinaryRelocator& relocator,
              std::span<const architecture::RelocationEntry> extra) noexcept;
} // namespace gbx::kernel::loader
