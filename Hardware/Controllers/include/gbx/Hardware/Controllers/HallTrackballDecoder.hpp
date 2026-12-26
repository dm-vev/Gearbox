/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   HallTrackballDecoder.hpp
 *
 * Edge-triggered 4-way Hall-effect trackball decoder with per-axis cooldown
 * filtering, cross-axis crosstalk lockout, detent pulse scaling, synthetic idle
 * release generation, and click-switch debouncing.
 *
 * Invariants:
 *   - Pure deterministic state machine; zero dynamic allocation, zero blocking.
 *   - First sample after construction or `Reset()` latches baseline electrical
 *     levels without emitting spurious boot transitions.
 *
 * Concurrency:
 *   - Caller-serialized; safe to invoke from a single polling task or timer tick.
 */

#pragma once

#include <cstdint>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::hardware::controllers
{

/// @brief Timing and electrical polarity tuning for the 4-way Hall-effect trackball.
struct TrackballDecoderConfig
{
    std::uint32_t axisCooldownUs{1'500U};     ///< Min interval between edges on one pin.
    std::uint32_t crossAxisLockoutUs{4'000U}; ///< Crosstalk blanking across orthogonal axes.
    std::uint32_t clickDebounceUs{10'000U};   ///< Required stable time for click edges.
    std::uint32_t syntheticReleaseTimeoutUs{50'000U}; ///< Idle timeout ending motion burst.
    std::uint8_t pulsesPerDetent{1U};                 ///< Raw edges accumulated per emitted tick.
    bool invertX{false};                              ///< Negate horizontal delta sign if true.
    bool invertY{false};                              ///< Negate vertical delta sign if true.
    bool clickActiveLow{true};                        ///< True when button pulls GPIO low.
};

/// @brief Raw instantaneous GPIO level snapshot for all five trackball sensor lines.
struct TrackballSampleInput
{
    bool upHigh{true};             ///< Raw logic level on Up Hall sensor pin.
    bool downHigh{true};           ///< Raw logic level on Down Hall sensor pin.
    bool leftHigh{true};           ///< Raw logic level on Left Hall sensor pin.
    bool rightHigh{true};          ///< Raw logic level on Right Hall sensor pin.
    bool clickHigh{true};          ///< Raw logic level on center click switch pin.
    std::uint64_t timestampUs{0U}; ///< Monotonic sample timestamp in microseconds.
};

/// @brief Decoded motion deltas, debounced button edges, and synthetic idle release flag.
struct TrackballDecodeOutput
{
    abstract::RawTrackballDelta delta{}; ///< Clamped motion delta and click edge counts.
    bool motionActive{false};            ///< True while within active roll burst window.
    bool syntheticRelease{false};        ///< True on transition from rolling to idle.
    bool anyEvent{false};                ///< True if motion, click edge, or release occurred.
};

/// @brief Edge-triggered Hall-effect trackball decoder with crosstalk and debounce guards.
class HallTrackballDecoder
{
public:
    /// @brief Constructs a decoder with validated configuration (clamps `pulsesPerDetent >= 1`).
    explicit HallTrackballDecoder(const TrackballDecoderConfig& config = {}) noexcept;

    /// @brief Updates timing and polarity parameters; rejects `pulsesPerDetent == 0`.
    [[nodiscard]] foundation::Status Configure(const TrackballDecoderConfig& config) noexcept;

    /// @brief Returns the currently active decoder configuration.
    [[nodiscard]] TrackballDecoderConfig Config() const noexcept;

    /// @brief Latches initial electrical levels without emitting spurious boot transitions.
    void Reset(const TrackballSampleInput& initialState) noexcept;

    /// @brief Consumes a new GPIO snapshot and emits filtered motion/click events.
    [[nodiscard]] TrackballDecodeOutput ProcessSample(const TrackballSampleInput& sample) noexcept;

    /// @brief Advances idle motion timeout and pending click debounce without new edges.
    [[nodiscard]] TrackballDecodeOutput PollIdleTimeout(std::uint64_t timestampUs) noexcept;

    /// @brief Returns the current debounced center-button pressed state.
    [[nodiscard]] bool IsButtonPressed() const noexcept;

    /// @brief Returns true while a trackball rolling burst is considered active.
    [[nodiscard]] bool IsMotionActive() const noexcept;

    /// @brief Diagnostic count of edges discarded by per-pin cooldown.
    [[nodiscard]] std::uint32_t RejectedCooldownEdges() const noexcept;

    /// @brief Diagnostic count of edges discarded by orthogonal cross-axis lockout.
    [[nodiscard]] std::uint32_t RejectedCrossAxisEdges() const noexcept;

private:
    enum class AxisGroup : std::uint8_t
    {
        None = 0,
        Horizontal = 1,
        Vertical = 2,
    };

    [[nodiscard]] bool TryAcceptDirectionEdge(bool prevHigh, bool curHigh, AxisGroup axis,
                                              std::uint64_t timestampUs,
                                              std::uint64_t& lastPinEdgeUs) noexcept;
    void UpdateClickState(bool clickHigh, std::uint64_t timestampUs,
                          TrackballDecodeOutput& out) noexcept;
    void CommitDetentScaling(std::int32_t stepX, std::int32_t stepY,
                             TrackballDecodeOutput& out) noexcept;
    [[nodiscard]] static std::int8_t ClampDelta(std::int32_t value) noexcept;

    TrackballDecoderConfig m_config{};
    TrackballSampleInput m_prevSample{};
    bool m_initialized{false};

    std::uint64_t m_lastUpEdgeUs{0U};
    std::uint64_t m_lastDownEdgeUs{0U};
    std::uint64_t m_lastLeftEdgeUs{0U};
    std::uint64_t m_lastRightEdgeUs{0U};
    std::uint64_t m_lastAcceptedMotionUs{0U};
    AxisGroup m_lastAcceptedAxis{AxisGroup::None};

    std::int32_t m_accumX{0};
    std::int32_t m_accumY{0};
    bool m_motionActive{false};

    bool m_debouncedPressed{false};
    bool m_pendingPressed{false};
    bool m_clickCandidateActive{false};
    std::uint64_t m_clickCandidateSinceUs{0U};

    std::uint32_t m_rejectedCooldownEdges{0U};
    std::uint32_t m_rejectedCrossAxisEdges{0U};
};

} // namespace gbx::hardware::controllers
