/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   InputTDeck.hpp
 *
 * Bootloader input driver for the I2C0 keyboard controller, GPIO edge-latched
 * trackball, and shared I2C0 master bus helpers. Uses a fixed 16-slot ring
 * buffer with zero heap allocation; single-threaded polled access expected.
 */

#pragma once

#include <array>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

/// Register-level I2C0 timing parameters computed for a target SCL frequency.
struct I2c0TimingConfig
{
    u32 busKhz{400U};
    u16 sclLowPeriod{50U};
    u16 sclHighPeriod{44U};
    u16 sclWaitHighPeriod{6U};
    u16 sdaHold{12U};
    u16 sdaSample{12U};
    u16 sclStartHold{25U};
    u16 sclRstartSetup{25U};
    u16 sclStopHold{25U};
    u16 sclStopSetup{25U};
    u8 filterThreshold{2U};
};

/// Polled I2C keyboard and edge-latched trackball driver implementing IBootInput.
class InputTDeck final : public IBootInput
{
public:
    static constexpr u32 kDefaultI2cKhz = 400U;
    static constexpr u32 kFallbackI2cKhz = 200U;
    static constexpr usize kTrackballQueueCapacity = 16U;

    InputTDeck() noexcept = default;

    /// Initializes trackball GPIO edge latches and optionally brings up I2C0.
    void Init(bool enableI2cKeyboard = true) noexcept;

    /// Polls both trackball queue and keyboard for the next input event.
    [[nodiscard]] BootInputEvent Poll() noexcept override;
    /// Drains the next latched trackball directional/click event if available.
    [[nodiscard]] BootInputEvent PollTrackball() noexcept;
    /// Polls the I2C keyboard for a raw non-zero ASCII byte.
    [[nodiscard]] bool PollRawAscii(u8& outChar) noexcept;
    /// Captures and returns raw trackball axis/click activity flags.
    [[nodiscard]] BootTrackballState ReadBootTrackball() noexcept override;
    /// Performs an atomic I2C0 write transaction to 7-bit address `addr7`.
    [[nodiscard]] bool I2cWriteBytes(u8 addr7, const u8* data, usize len,
                                     bool* outNack = nullptr) noexcept;
    /// Performs an I2C0 repeated-start write-then-read transaction.
    [[nodiscard]] bool I2cWriteRead(u8 addr7, const u8* tx, usize txLen, u8* rx, usize rxLen,
                                    bool* outNack = nullptr) noexcept;
    /// Latches pending GPIO trackball Hall-sensor transitions into the queue.
    void CaptureTrackballEdges(u32 nowMs) noexcept;
    // Bits 0..3 correspond to Up, Down, Left, Right. Only raw samples need filtering.
    void SampleTrackball(u8 edges, bool clickPressed, u32 nowMs) noexcept;
    /// Injects an already decoded event (host playback).
    bool InjectTrackballEdge(BootInputKey key, bool pressed, u32 nowMs) noexcept;
    /// Computes deterministic I2C0 register timing values for `busKhz`.
    [[nodiscard]] static I2c0TimingConfig ComputeI2c0Timing(u32 busKhz) noexcept;
    /// Steps I2C0 down to fallback clock after repeated keyboard NACKs.
    void NoteKeyboardNack() noexcept;
    /// Explicitly configures the I2C0 bus clock (clamped 100..400 kHz).
    void SetI2cClockKhz(u32 busKhz) noexcept;

    /// Sets the minimum polling interval for the I2C keyboard (clamped 8..500 ms).
    void SetI2cPollIntervalMs(u32 intervalMs) noexcept
    {
        m_i2cPollIntervalMs = (intervalMs < 8u) ? 8u : ((intervalMs > 500u) ? 500u : intervalMs);
    }
    /// Sets the keyboard backlight PWM level via the I2C keyboard controller.
    void SetKeyboardBacklight(u8 level) noexcept;
    void SyncKeyboardBacklight(u8 level, u32 nowMs) noexcept;
    void ResetTrackball() noexcept;
#if !defined(__XTENSA__)
    void SetHostBacklightAck(bool ack) noexcept { m_hostBacklightAck = ack; }
    void InjectHostKeyboardByte(u8 value) noexcept { m_hostKeyboardByte = value; }
#endif
    /// Suspends or resumes I2C0 polling transactions.
    void SetI2cSuspended(bool suspended) noexcept;

    /// Returns true if any trackball pin shows activity or queued events.
    [[nodiscard]] bool HasAnyTrackballActivity() const noexcept;
    [[nodiscard]] u32 I2cPollIntervalMs() const noexcept { return m_i2cPollIntervalMs; }
    [[nodiscard]] u32 I2cClockKhz() const noexcept { return m_i2cClockKhz; }
    [[nodiscard]] u32 DroppedTrackballPulses() const noexcept { return m_droppedPulses; }
    [[nodiscard]] bool IsI2cSuspended() const noexcept { return m_i2cSuspended; }
    [[nodiscard]] u8 KeyboardBacklightLevel() const noexcept { return m_keyboardBacklightLevel; }

private:
    void InitI2c0() noexcept;
    [[nodiscard]] static u32 LatchedTrackballPins() noexcept;
    void ConfigureTrackballEdgeLatches() noexcept;
    bool PushTrackballEvent(const BootInputEvent& ev) noexcept;
    bool PopTrackballEvent(BootInputEvent& outEv) noexcept;
    void ConfigureOpenDrainPin(u8 gpio, u32 signalIdx) noexcept;
    void ResetI2cFifos() noexcept;
    [[nodiscard]] bool PrepareI2cTransfer() noexcept;
    [[nodiscard]] bool RunI2cTransaction(bool* outNack = nullptr) noexcept;
    [[nodiscard]] bool ReadKeyboardByte(u8& outChar) noexcept;
    [[nodiscard]] static BootInputKey MapAsciiToKey(u8 ch) noexcept;

#if !defined(__XTENSA__)
    bool m_hostBacklightAck{true};
    u8 m_hostKeyboardByte{};
#endif
    bool m_i2cEnabled{false};
    bool m_i2cSuspended{false};
    u8 m_keyboardBacklightLevel{0};
    u32 m_i2cClockKhz{kDefaultI2cKhz};
    u32 m_i2cPollIntervalMs{8};
    u32 m_lastI2cPollMs{0};
    u32 m_droppedPulses{0};
    std::array<bool, 4> m_prevHallLevels{};
    std::array<u32, 4> m_lastAxisPulseMs{};
    u32 m_lastBacklightAttemptMs{};
    u8 m_seenAxes{};
    u8 m_lastAxis{};
    bool m_clickCandidate{};
    bool m_retryBacklight{};
    bool m_clickPressed{false};
    u32 m_lastClickChangeMs{0};
    BootInputKey m_pendingReleaseKey{BootInputKey::None};
    std::array<BootInputEvent, kTrackballQueueCapacity> m_tbQueue{};
    u8 m_tbHead{0};
    u8 m_tbTail{0};
    u8 m_tbCount{0};
};

} // namespace gbx::bootloader::esp32s3
