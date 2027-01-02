/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   HardwareBringup.hpp
 *
 * Singleton SoC bringup facade covering watchdogs, SYSTIMER, GPIO helpers,
 * dual UART0/USB-Serial-JTAG logging, reboot, and power-off sequences.
 * Static instance only (zero heap); single-threaded boot context assumed.
 */

#pragma once

#include <string_view>

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

/// Minimal World0 hardware bringup and diagnostic console controller.
class HardwareBringup
{
public:
    constexpr HardwareBringup() noexcept = default;

    /// Returns the process-wide static bringup singleton.
    static HardwareBringup& Instance() noexcept;

    /// Performs early clock, watchdog, SYSTIMER, and power-latch initialization.
    void EarlyInit() noexcept;
    /// Disables all boot-time watchdogs (MWDT0, MWDT1, RWDT, SWD).
    void DisableWatchdogs() noexcept;
    /// Arms MWDT0 stage-0 timeout for the requested duration in milliseconds.
    void ConfigureWatchdog(u32 timeoutMs) noexcept;
    /// Feeds the currently armed MWDT0 watchdog to prevent reset.
    void FeedWatchdog() noexcept;
    /// Disarms MWDT0 while leaving other watchdog configuration untouched.
    void DisableActiveWatchdog() noexcept;
    /// Enables SYSTIMER UNIT0 for monotonic millisecond tracking.
    void EnableSystimer() noexcept;
    /// Drives the board peripheral power-latch pin high.
    void LatchBoardPower() noexcept;

    /// Configures `gpio` as a push-pull output initialized to `initialHigh`.
    void ConfigureGpioOutput(u8 gpio, bool initialHigh) noexcept;
    /// Configures `gpio` as an input with internal pull-up enabled.
    void ConfigureGpioInputPullup(u8 gpio) noexcept;
    /// Sets the output level of a previously configured output GPIO.
    void WriteGpio(u8 gpio, bool high) noexcept;
    /// Samples the current digital input level of `gpio`.
    [[nodiscard]] bool ReadGpio(u8 gpio) const noexcept;

    /// Enables or disables mirroring log output to the USB-Serial-JTAG EP.
    void SetUsbSerialEnabled(bool enabled) noexcept;
    /// Writes a single byte to active diagnostic consoles.
    void LogChar(char ch) noexcept;
    /// Writes a string view to active diagnostic consoles.
    void Log(std::string_view text) noexcept;
    /// Writes a string view followed by CRLF and flushes USB-Serial-JTAG.
    void LogLine(std::string_view text) noexcept;
    /// Formats and logs a 32-bit value as `0xXXXXXXXX`.
    void LogHex(u32 value) noexcept;

    /// Busy-waits for approximately `us` microseconds using ROM delay.
    void DelayUs(u32 us) const noexcept;
    /// Returns elapsed milliseconds derived from SYSTIMER UNIT0.
    [[nodiscard]] u32 MonotonicMs() const noexcept;
    // Called while the second core is parked. Compensate only time lost by SYSTIMER.
    void AccountSleep(u32 beforeMs, u32 rtcElapsedMs) noexcept;
    /// Returns the latched hardware reset reason code for CPU0.
    [[nodiscard]] u32 ResetReasonCpu0() const noexcept;
    /// Returns the configured CPU0 clock frequency in megahertz.
    [[nodiscard]] u32 CpuFrequencyMhz() const noexcept;

    /// Triggers an immediate software SoC reset.
    void Reboot() noexcept;
    /// Cuts latched power and parks the CPU in deep sleep if still powered.
    void PowerOff() noexcept;

private:
    void FlushUsbSerial() noexcept;
    void WriteUsbSerialChar(char ch) noexcept;
    void WriteUart0Char(char ch) const noexcept;

    u32 m_sleepOffsetMs{};
    bool m_usbSerialEnabled{true};
    u32 m_usbSerialPending{0};
};

} // namespace gbx::bootloader::esp32s3
