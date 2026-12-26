/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualDisplayDevice.cpp
 *
 * Implementation of the 320x240 RGB565 virtual display framebuffer, bounds
 * validation, dirty-rect union tracking, RGB888 GRAM readback, and CRC-32 hash.
 */

#include "gbx/Devices/HostSimulatorDevice/VirtualDisplayDevice.hpp"

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::devices::host_simulator
{

using hardware::abstract::DisplayCapabilities;
using hardware::abstract::DisplayGammaPreset;
using hardware::abstract::DisplayOrientation;
using hardware::abstract::DisplayPixelByteOrder;
using hardware::abstract::DisplayPixelFormat;
using hardware::abstract::DisplayPresentAsyncCallback;
using hardware::abstract::DisplayRectangle;
using hardware::abstract::DisplaySelfTestDiagnostics;
using hardware::abstract::DisplayTearingEffectMode;
using hardware::abstract::HardwarePowerState;

foundation::Status VirtualDisplayDevice::initialize() noexcept
{
    m_framebuffer.fill(0U);
    m_powerState = HardwarePowerState::Active;
    m_backlightPermille = 800U;
    m_scrollOffset = 0U;
    m_flushCount = 0U;
    m_lastDirtyRect = {};
    m_inverted = false;
    m_blanked = false;
    return foundation::Status::ok();
}

foundation::Status VirtualDisplayDevice::set_power_state(HardwarePowerState targetState) noexcept
{
    m_powerState = targetState;
    return foundation::Status::ok();
}

HardwarePowerState VirtualDisplayDevice::power_state() const noexcept
{
    return m_powerState;
}

DisplayCapabilities VirtualDisplayDevice::capabilities() const noexcept
{
    DisplayCapabilities caps{};
    caps.width_pixels = kWidthPixels;
    caps.height_pixels = kHeightPixels;
    caps.native_pixel_format = DisplayPixelFormat::Rgb565LittleEndian;
    caps.pixel_byte_order = DisplayPixelByteOrder::LittleEndianCpuNative;
    caps.supports_partial_window_update = true;
    caps.supports_variable_backlight = true;
    caps.supports_async_dma_present = true;
    caps.supports_hardware_vertical_scroll = true;
    caps.supports_tearing_effect_vsync = true;
    caps.supports_gram_readback = true;
    caps.total_gram_scroll_lines = kHeightPixels;
    caps.nominal_refresh_hz = 60U;
    return caps;
}

foundation::Status VirtualDisplayDevice::set_orientation(DisplayOrientation orientation) noexcept
{
    m_orientation = orientation;
    return foundation::Status::ok();
}

bool VirtualDisplayDevice::IsValidRegion(DisplayRectangle region) const noexcept
{
    if (region.width == 0U || region.height == 0U)
    {
        return false;
    }
    const auto endX = static_cast<std::uint32_t>(region.x) + region.width;
    const auto endY = static_cast<std::uint32_t>(region.y) + region.height;
    return endX <= kWidthPixels && endY <= kHeightPixels;
}

void VirtualDisplayDevice::RecordDirtyRect(DisplayRectangle region) noexcept
{
    if (m_lastDirtyRect.width == 0U || m_lastDirtyRect.height == 0U)
    {
        m_lastDirtyRect = region;
        return;
    }
    const std::uint16_t minX = (region.x < m_lastDirtyRect.x) ? region.x : m_lastDirtyRect.x;
    const std::uint16_t minY = (region.y < m_lastDirtyRect.y) ? region.y : m_lastDirtyRect.y;
    const auto endX1 = static_cast<std::uint16_t>(region.x + region.width);
    const auto endX2 = static_cast<std::uint16_t>(m_lastDirtyRect.x + m_lastDirtyRect.width);
    const auto endY1 = static_cast<std::uint16_t>(region.y + region.height);
    const auto endY2 = static_cast<std::uint16_t>(m_lastDirtyRect.y + m_lastDirtyRect.height);
    m_lastDirtyRect = {minX, minY,
                       static_cast<std::uint16_t>(((endX1 > endX2) ? endX1 : endX2) - minX),
                       static_cast<std::uint16_t>(((endY1 > endY2) ? endY1 : endY2) - minY)};
}

foundation::Status
VirtualDisplayDevice::present_rectangle(DisplayRectangle region,
                                        std::span<const std::uint8_t> pixelBytes) noexcept
{
    if (!IsValidRegion(region))
    {
        return foundation::StatusCode::OutOfRange;
    }
    const std::size_t rowBytes = static_cast<std::size_t>(region.width) * 2U;
    if (pixelBytes.size() < rowBytes * region.height)
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    for (std::uint16_t row = 0U; row < region.height; ++row)
    {
        const std::size_t dstOffset =
            (static_cast<std::size_t>(region.y + row) * kWidthPixels) + region.x;
        const std::uint8_t* srcRow = pixelBytes.data() + (static_cast<std::size_t>(row) * rowBytes);
        for (std::uint16_t col = 0U; col < region.width; ++col)
        {
            m_framebuffer[dstOffset + col] =
                foundation::read_little_endian_u16(srcRow + (static_cast<std::size_t>(col) * 2U));
        }
    }
    RecordDirtyRect(region);
    ++m_flushCount;
    return foundation::Status::ok();
}

foundation::Status VirtualDisplayDevice::present_rectangle_async(
    DisplayRectangle region, std::span<const std::uint8_t> pixelBytes,
    DisplayPresentAsyncCallback callback, void* callbackContext) noexcept
{
    const foundation::Status status = present_rectangle(region, pixelBytes);
    if (callback != nullptr)
    {
        callback(callbackContext, status);
    }
    return status;
}

foundation::Status VirtualDisplayDevice::wait_present_complete(foundation::Duration) noexcept
{
    return foundation::Status::ok();
}

foundation::Status
VirtualDisplayDevice::set_vertical_scroll_area(std::uint16_t topFixedLines,
                                               std::uint16_t scrollAreaLines,
                                               std::uint16_t bottomFixedLines) noexcept
{
    const std::uint32_t total =
        static_cast<std::uint32_t>(topFixedLines) + scrollAreaLines + bottomFixedLines;
    return (total == kHeightPixels) ? foundation::Status::ok()
                                    : foundation::Status{foundation::StatusCode::InvalidArgument};
}

foundation::Status
VirtualDisplayDevice::set_vertical_scroll_offset(std::uint16_t scrollStartLine) noexcept
{
    if (scrollStartLine >= kHeightPixels)
    {
        return foundation::StatusCode::OutOfRange;
    }
    m_scrollOffset = scrollStartLine;
    return foundation::Status::ok();
}

foundation::Status VirtualDisplayDevice::configure_tearing_effect(DisplayTearingEffectMode) noexcept
{
    return foundation::Status::ok();
}

foundation::Status VirtualDisplayDevice::wait_for_vsync(foundation::Duration) noexcept
{
    return foundation::Status::ok();
}

foundation::Status VirtualDisplayDevice::set_gamma_preset(DisplayGammaPreset) noexcept
{
    return foundation::Status::ok();
}

foundation::Status VirtualDisplayDevice::set_color_inversion(bool inverted) noexcept
{
    m_inverted = inverted;
    return foundation::Status::ok();
}

foundation::Status VirtualDisplayDevice::set_backlight_permille(std::uint16_t permille) noexcept
{
    if (permille > 1000U)
    {
        return foundation::StatusCode::OutOfRange;
    }
    m_backlightPermille = permille;
    return foundation::Status::ok();
}

std::uint16_t VirtualDisplayDevice::backlight_permille() const noexcept
{
    return m_backlightPermille;
}

foundation::Status VirtualDisplayDevice::set_blanked(bool blanked) noexcept
{
    m_blanked = blanked;
    return foundation::Status::ok();
}

foundation::Status
VirtualDisplayDevice::read_gram_rectangle(DisplayRectangle region,
                                          std::span<std::uint8_t> outRgb888Bytes) noexcept
{
    if (!IsValidRegion(region))
    {
        return foundation::StatusCode::OutOfRange;
    }
    const std::size_t required = static_cast<std::size_t>(region.width) * region.height * 3U;
    if (outRgb888Bytes.size() < required)
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    std::size_t outIdx = 0U;
    for (std::uint16_t row = 0U; row < region.height; ++row)
    {
        const std::size_t srcBase =
            (static_cast<std::size_t>(region.y + row) * kWidthPixels) + region.x;
        for (std::uint16_t col = 0U; col < region.width; ++col)
        {
            const std::uint16_t px = m_framebuffer[srcBase + col];
            const auto r5 = static_cast<std::uint8_t>((px >> 11U) & 0x1FU);
            const auto g6 = static_cast<std::uint8_t>((px >> 5U) & 0x3FU);
            const auto b5 = static_cast<std::uint8_t>(px & 0x1FU);
            outRgb888Bytes[outIdx++] = static_cast<std::uint8_t>((r5 << 3U) | (r5 >> 2U));
            outRgb888Bytes[outIdx++] = static_cast<std::uint8_t>((g6 << 2U) | (g6 >> 4U));
            outRgb888Bytes[outIdx++] = static_cast<std::uint8_t>((b5 << 3U) | (b5 >> 2U));
        }
    }
    return foundation::Status::ok();
}

foundation::Expected<DisplaySelfTestDiagnostics> VirtualDisplayDevice::run_self_test() noexcept
{
    DisplaySelfTestDiagnostics diag{};
    diag.manufacturer_id = 0x85U;
    diag.driver_version_id = 0x52U;
    diag.driver_module_id = static_cast<std::uint8_t>(m_orientation);
    diag.sleep_out_active = (m_powerState == HardwarePowerState::Active);
    diag.display_output_on = !m_blanked;
    diag.bus_communication_healthy = true;
    return diag;
}

std::span<const std::uint16_t> VirtualDisplayDevice::FramebufferPixels() const noexcept
{
    return m_framebuffer;
}

std::uint32_t VirtualDisplayDevice::FramebufferCrc32() const noexcept
{
    const auto bytes = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(m_framebuffer.data()), kFramebufferBytes};
    return foundation::Crc32::Compute(bytes);
}

std::uint32_t VirtualDisplayDevice::FlushCount() const noexcept
{
    return m_flushCount;
}

std::uint16_t VirtualDisplayDevice::ScrollOffset() const noexcept
{
    return m_scrollOffset;
}

bool VirtualDisplayDevice::IsInverted() const noexcept
{
    return m_inverted;
}

DisplayRectangle VirtualDisplayDevice::LastDirtyRect() const noexcept
{
    return m_lastDirtyRect;
}

void VirtualDisplayDevice::ClearDirtyRect() noexcept
{
    m_lastDirtyRect = {};
}

} // namespace gbx::devices::host_simulator
