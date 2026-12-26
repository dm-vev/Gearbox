/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestHostSimulator.cpp
 *
 * Unit tests for host simulator framebuffer, input pump, and timing shim.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include "gbx/Devices/HostSimulatorDevice/VirtualDisplayDevice.hpp"
#include "gbx/Devices/HostSimulatorDevice/VirtualKeyboardDevice.hpp"
#include "gbx/Devices/HostSimulatorDevice/VirtualSdStorageDevice.hpp"
#include "gbx/Devices/HostSimulatorDevice/VirtualTouchDevice.hpp"
#include "gbx/Devices/HostSimulatorDevice/VirtualTrackballDevice.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Simulator/HostDirectoryBlockBackend.hpp"
#include "gbx/Simulator/PpmFrameExporter.hpp"

namespace
{

gbx::devices::host_simulator::VirtualDisplayDevice g_display{};

int Fail(const char* message) noexcept
{
    (void)std::fputs(message, stderr);
    (void)std::fputc('\n', stderr);
    return 1;
}

bool TestVirtualDisplay() noexcept
{
    using gbx::hardware::abstract::DisplayRectangle;

    if (!g_display.initialize().is_ok())
    {
        return false;
    }
    const std::uint32_t blankCrc = g_display.FramebufferCrc32();

    std::array<std::uint8_t, 4U * 2U * 2U> patch{};
    for (std::size_t i = 0U; i < patch.size(); i += 2U)
    {
        gbx::foundation::write_little_endian_u16(patch.data() + i, 0xF800U);
    }
    const DisplayRectangle rect{10U, 20U, 4U, 2U};
    if (!g_display.present_rectangle(rect, patch).is_ok())
    {
        return false;
    }
    const std::uint32_t crcAfter = g_display.FramebufferCrc32();
    const auto dirty = g_display.LastDirtyRect();
    if (crcAfter == blankCrc || g_display.FlushCount() != 1U || dirty.x != 10U || dirty.y != 20U ||
        dirty.width != 4U || dirty.height != 2U)
    {
        return false;
    }

    std::array<std::uint8_t, 4U * 2U * 3U> rgb888{};
    if (!g_display.read_gram_rectangle(rect, rgb888).is_ok())
    {
        return false;
    }
    return rgb888[0] == 255U && rgb888[1] == 0U && rgb888[2] == 0U;
}

bool TestVirtualInputs() noexcept
{
    using gbx::devices::host_simulator::VirtualKeyboardDevice;
    using gbx::devices::host_simulator::VirtualTouchDevice;
    using gbx::devices::host_simulator::VirtualTrackballDevice;
    using gbx::hardware::abstract::RawKeyScanEvent;
    using gbx::hardware::abstract::RawTouchPoint;
    using gbx::hardware::abstract::RawTrackballDelta;

    VirtualKeyboardDevice keyboard{};
    RawKeyScanEvent keyIn{};
    keyIn.scan_code = 0x1EU;
    keyIn.translated_ascii = 'a';
    keyIn.pressed = true;
    RawKeyScanEvent keyOut{};
    if (!keyboard.initialize().is_ok() || !keyboard.EnqueueKeyEvent(keyIn).is_ok())
    {
        return false;
    }
    const auto polled = keyboard.poll_key_event(keyOut);
    if (!polled.has_value() || !polled.value() || keyOut.translated_ascii != 'a')
    {
        return false;
    }

    VirtualTrackballDevice trackball{};
    if (!trackball.initialize().is_ok())
    {
        return false;
    }
    trackball.InjectMotion(3, -2);
    trackball.InjectClick(true);
    trackball.InjectClick(false);
    RawTrackballDelta delta{};
    if (!trackball.read_accumulated_delta(delta).is_ok() || delta.delta_x != 3 ||
        delta.delta_y != -2 || delta.click_press_edges != 1U || delta.click_release_edges != 1U)
    {
        return false;
    }

    VirtualTouchDevice touch{};
    RawTouchPoint pt{};
    pt.x = 120U;
    pt.y = 80U;
    pt.touching = true;
    std::array<RawTouchPoint, 2U> outPts{};
    if (!touch.initialize().is_ok() || !touch.InjectTouchPoint(pt).is_ok())
    {
        return false;
    }
    const auto count = touch.read_touch_points(outPts);
    return count.has_value() && count.value() == 1U && outPts[0].x == 120U && outPts[0].y == 80U;
}

bool TestVirtualSdPersistence() noexcept
{
    using gbx::devices::host_simulator::VirtualSdStorageDevice;
    using gbx::simulator::HostDirectoryBlockBackend;

    std::array<char, 96U> dirPath{};
    std::array<char, 128U> imgPath{};
    const auto pid = static_cast<unsigned long>(::getpid());
    (void)std::snprintf(dirPath.data(), dirPath.size(), "/tmp/gbx_sd_%lu", pid);
    (void)std::snprintf(imgPath.data(), imgPath.size(), "/tmp/gbx_sd_%lu/sdcard.img", pid);

    std::array<std::uint8_t, 512U> txBlock{};
    for (std::size_t i = 0U; i < txBlock.size(); ++i)
    {
        txBlock[i] = static_cast<std::uint8_t>(i & 0xFFU);
    }

    bool ok = false;
    {
        HostDirectoryBlockBackend backend{};
        if (backend.Open(dirPath.data(), 8U, false).is_ok())
        {
            VirtualSdStorageDevice sd{&backend};
            ok = sd.is_media_present() && sd.geometry().total_blocks == 8U &&
                 sd.write_blocks(2U, 1U, txBlock).is_ok() && sd.flush().is_ok();
        }
    }

    if (ok)
    {
        HostDirectoryBlockBackend reopen{};
        std::array<std::uint8_t, 512U> rxBlock{};
        if (reopen.Open(dirPath.data(), 8U, true).is_ok())
        {
            VirtualSdStorageDevice sdReopen{&reopen};
            ok = sdReopen.read_blocks(2U, 1U, rxBlock).is_ok() &&
                 std::memcmp(txBlock.data(), rxBlock.data(), txBlock.size()) == 0;
        }
        else
        {
            ok = false;
        }
    }

    (void)::unlink(imgPath.data());
    (void)::rmdir(dirPath.data());
    return ok;
}

bool TestPpmExport() noexcept
{
    std::array<char, 96U> ppmPath{};
    (void)std::snprintf(ppmPath.data(), ppmPath.size(), "/tmp/gbx_ppm_%lu.ppm",
                        static_cast<unsigned long>(::getpid()));

    const std::array<std::uint16_t, 4U> pixels = {0xF800U, 0x07E0U, 0x001FU, 0xFFFFU};
    if (!gbx::simulator::PpmFrameExporter::WritePpmFile(ppmPath.data(), 2U, 2U, pixels, 2U).is_ok())
    {
        return false;
    }
    std::FILE* file = std::fopen(ppmPath.data(), "rb");
    if (file == nullptr)
    {
        (void)::unlink(ppmPath.data());
        return false;
    }
    std::array<char, 32U> buf{};
    const std::size_t n = std::fread(buf.data(), 1U, buf.size(), file);
    (void)std::fclose(file);
    (void)::unlink(ppmPath.data());
    return n >= 19U && std::memcmp(buf.data(), "P6\n2 2\n255\n", 11U) == 0;
}

} // namespace

int main()
{
    if (!TestVirtualDisplay())
    {
        return Fail("TestHostSimulator: VirtualDisplayDevice failed");
    }
    if (!TestVirtualInputs())
    {
        return Fail("TestHostSimulator: Virtual input devices failed");
    }
    if (!TestVirtualSdPersistence())
    {
        return Fail("TestHostSimulator: VirtualSdStorageDevice persistence failed");
    }
    if (!TestPpmExport())
    {
        return Fail("TestHostSimulator: PpmFrameExporter failed");
    }
    (void)std::puts("TestHostSimulator: PASS");
    return 0;
}
