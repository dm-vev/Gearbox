#pragma once

#include <cstdint>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::hardware::controllers
{

// Timing and electrical polarity tuning for the 4-way Hall-effect trackball.
struct TrackballDecoderConfig
{
    std::uint32_t axisCooldownUs{1'500U};
    std::uint32_t crossAxisLockoutUs{4'000U};
    std::uint32_t clickDebounceUs{10'000U};
    std::uint32_t syntheticReleaseTimeoutUs{50'000U};
    std::uint8_t pulsesPerDetent{1U};
    bool invertX{false};
    bool invertY{false};
    bool clickActiveLow{true};
};

// Raw instantaneous GPIO level snapshot for all five trackball sensor lines.
struct TrackballSampleInput
{
    bool upHigh{true};
    bool downHigh{true};
    bool leftHigh{true};
    bool rightHigh{true};
    bool clickHigh{true};
    std::uint64_t timestampUs{0U};
};

// Decoded motion deltas, debounced button edges, and synthetic idle release flag.
struct TrackballDecodeOutput
{
    abstract::RawTrackballDelta delta{};
    bool motionActive{false};
    bool syntheticRelease{false};
    bool anyEvent{false};
};

// Edge-triggered (HIGH <-> LOW) Hall-effect trackball decoder with per-axis cooldown,
// cross-axis crosstalk lockout, synthetic release timeout, and click switch debounce.
class HallTrackballDecoder
{
public:
    explicit HallTrackballDecoder(const TrackballDecoderConfig& config = {}) noexcept;

    [[nodiscard]] foundation::Status Configure(const TrackballDecoderConfig& config) noexcept;
    [[nodiscard]] TrackballDecoderConfig Config() const noexcept;

    // Latches initial electrical levels without emitting spurious boot transitions.
    void Reset(const TrackballSampleInput& initialState) noexcept;

    [[nodiscard]] TrackballDecodeOutput ProcessSample(const TrackballSampleInput& sample) noexcept;
    [[nodiscard]] TrackballDecodeOutput PollIdleTimeout(std::uint64_t timestampUs) noexcept;

    [[nodiscard]] bool IsButtonPressed() const noexcept;
    [[nodiscard]] bool IsMotionActive() const noexcept;
    [[nodiscard]] std::uint32_t RejectedCooldownEdges() const noexcept;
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
