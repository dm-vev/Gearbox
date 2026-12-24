#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Status.hpp"

namespace gbx::simulator
{

// Exports an RGB565 framebuffer to binary P6 PPM and computes deterministic CRC-32 hashes.
class PpmFrameExporter
{
public:
    [[nodiscard]] static std::uint32_t
    ComputeGoldenCrc32(std::span<const std::uint16_t> pixels) noexcept;

    [[nodiscard]] static foundation::Status WritePpmFile(std::string_view filePath,
                                                         std::uint16_t width, std::uint16_t height,
                                                         std::span<const std::uint16_t> pixels,
                                                         std::size_t stridePixels) noexcept;
};

} // namespace gbx::simulator
