/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: GbxHostSystemRuntime
 * File:   PpmFrameExporter.cpp
 *
 * RGB565-to-RGB888 bit-replicated expansion, binary P6 PPM writer, and
 * CRC-32 golden frame checksum computation for headless UI verification.
 */

#include "gbx/Simulator/PpmFrameExporter.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <limits>

#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Simulator/HostDirectoryBlockBackend.hpp"

namespace gbx::simulator
{

namespace
{

constexpr std::size_t kMaxRowWidthPixels = 1024U;

void ExpandPixelRgb888(std::uint16_t px, std::uint8_t* dst) noexcept
{
    const auto r5 = static_cast<std::uint8_t>((px >> 11U) & 0x1FU);
    const auto g6 = static_cast<std::uint8_t>((px >> 5U) & 0x3FU);
    const auto b5 = static_cast<std::uint8_t>(px & 0x1FU);
    dst[0] = static_cast<std::uint8_t>((r5 << 3U) | (r5 >> 2U));
    dst[1] = static_cast<std::uint8_t>((g6 << 2U) | (g6 >> 4U));
    dst[2] = static_cast<std::uint8_t>((b5 << 3U) | (b5 >> 2U));
}

} // namespace

std::uint32_t PpmFrameExporter::ComputeGoldenCrc32(std::span<const std::uint16_t> pixels) noexcept
{
    const auto bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(pixels.data()), pixels.size() * 2U};
    return foundation::Crc32::Compute(bytes);
}

foundation::Status PpmFrameExporter::WritePpmFile(std::string_view filePath, std::uint16_t width,
                                                  std::uint16_t height,
                                                  std::span<const std::uint16_t> pixels,
                                                  std::size_t stridePixels) noexcept
{
    if (filePath.empty() || width == 0U || height == 0U || stridePixels < width ||
        width > kMaxRowWidthPixels)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const auto rowsBeforeLast = static_cast<std::size_t>(height - 1U);
    if (rowsBeforeLast > ((std::numeric_limits<std::size_t>::max() - width) / stridePixels) ||
        pixels.size() < ((rowsBeforeLast * stridePixels) + width))
    {
        return foundation::StatusCode::BufferTooSmall;
    }

    std::array<char, HostDirectoryBlockBackend::kMaxPathBytes> pathBuf{};
    if (filePath.size() >= pathBuf.size())
    {
        return foundation::StatusCode::PathTooLong;
    }
    std::memcpy(pathBuf.data(), filePath.data(), filePath.size());
    pathBuf[filePath.size()] = '\0';

    std::FILE* file = std::fopen(pathBuf.data(), "wb");
    if (file == nullptr)
    {
        return foundation::StatusCode::InputOutputError;
    }
    if (std::fprintf(file, "P6\n%u %u\n255\n", width, height) <= 0)
    {
        (void)std::fclose(file);
        return foundation::StatusCode::InputOutputError;
    }

    std::array<std::uint8_t, kMaxRowWidthPixels * 3U> rowBuf{};
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 3U;
    for (std::uint16_t y = 0U; y < height; ++y)
    {
        const std::size_t rowBase = static_cast<std::size_t>(y) * stridePixels;
        for (std::uint16_t x = 0U; x < width; ++x)
        {
            ExpandPixelRgb888(pixels[rowBase + x],
                              rowBuf.data() + (static_cast<std::size_t>(x) * 3U));
        }
        if (std::fwrite(rowBuf.data(), 1U, rowBytes, file) != rowBytes)
        {
            (void)std::fclose(file);
            return foundation::StatusCode::InputOutputError;
        }
    }

    return (std::fclose(file) == 0) ? foundation::Status::ok()
                                    : foundation::Status{foundation::StatusCode::InputOutputError};
}

} // namespace gbx::simulator
