/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   HallTrackballDecoder.cpp
 *
 * Implementation of edge-triggered Hall-effect trackball decoding, per-axis
 * cooldown, cross-axis crosstalk lockout, detent scaling, and click debounce.
 */

#include "gbx/Hardware/Controllers/HallTrackballDecoder.hpp"

namespace gbx::hardware::controllers
{

HallTrackballDecoder::HallTrackballDecoder(const TrackballDecoderConfig& config) noexcept
    : m_config(config)
{
    if (m_config.pulsesPerDetent == 0U)
    {
        m_config.pulsesPerDetent = 1U;
    }
}

foundation::Status HallTrackballDecoder::Configure(const TrackballDecoderConfig& config) noexcept
{
    if (config.pulsesPerDetent == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_config = config;
    return foundation::Status::ok();
}

TrackballDecoderConfig HallTrackballDecoder::Config() const noexcept
{
    return m_config;
}

void HallTrackballDecoder::Reset(const TrackballSampleInput& initialState) noexcept
{
    m_prevSample = initialState;
    m_initialized = true;
    m_lastUpEdgeUs = 0U;
    m_lastDownEdgeUs = 0U;
    m_lastLeftEdgeUs = 0U;
    m_lastRightEdgeUs = 0U;
    m_lastAcceptedMotionUs = 0U;
    m_lastAcceptedAxis = AxisGroup::None;
    m_accumX = 0;
    m_accumY = 0;
    m_motionActive = false;
    const bool pressed = m_config.clickActiveLow ? !initialState.clickHigh : initialState.clickHigh;
    m_debouncedPressed = pressed;
    m_pendingPressed = pressed;
    m_clickCandidateActive = false;
    m_clickCandidateSinceUs = initialState.timestampUs;
    m_rejectedCooldownEdges = 0U;
    m_rejectedCrossAxisEdges = 0U;
}

TrackballDecodeOutput
HallTrackballDecoder::ProcessSample(const TrackballSampleInput& sample) noexcept
{
    TrackballDecodeOutput out{};
    if (!m_initialized)
    {
        Reset(sample);
        out.delta.button_pressed = m_debouncedPressed;
        return out;
    }

    std::int32_t stepX = 0;
    std::int32_t stepY = 0;
    if (TryAcceptDirectionEdge(m_prevSample.rightHigh, sample.rightHigh, AxisGroup::Horizontal,
                               sample.timestampUs, m_lastRightEdgeUs))
    {
        stepX += 1;
    }
    if (TryAcceptDirectionEdge(m_prevSample.leftHigh, sample.leftHigh, AxisGroup::Horizontal,
                               sample.timestampUs, m_lastLeftEdgeUs))
    {
        stepX -= 1;
    }
    if (TryAcceptDirectionEdge(m_prevSample.downHigh, sample.downHigh, AxisGroup::Vertical,
                               sample.timestampUs, m_lastDownEdgeUs))
    {
        stepY += 1;
    }
    if (TryAcceptDirectionEdge(m_prevSample.upHigh, sample.upHigh, AxisGroup::Vertical,
                               sample.timestampUs, m_lastUpEdgeUs))
    {
        stepY -= 1;
    }

    m_prevSample = sample;

    if (stepX != 0 || stepY != 0)
    {
        CommitDetentScaling(stepX, stepY, out);
        m_motionActive = true;
    }
    else if (m_motionActive && m_config.syntheticReleaseTimeoutUs > 0U &&
             sample.timestampUs >= m_lastAcceptedMotionUs &&
             (sample.timestampUs - m_lastAcceptedMotionUs) >= m_config.syntheticReleaseTimeoutUs)
    {
        m_motionActive = false;
        out.syntheticRelease = true;
        out.anyEvent = true;
    }

    UpdateClickState(sample.clickHigh, sample.timestampUs, out);
    out.motionActive = m_motionActive;
    out.delta.button_pressed = m_debouncedPressed;
    return out;
}

TrackballDecodeOutput HallTrackballDecoder::PollIdleTimeout(std::uint64_t timestampUs) noexcept
{
    TrackballDecodeOutput out{};
    out.delta.button_pressed = m_debouncedPressed;
    if (m_motionActive && m_config.syntheticReleaseTimeoutUs > 0U &&
        timestampUs >= m_lastAcceptedMotionUs &&
        (timestampUs - m_lastAcceptedMotionUs) >= m_config.syntheticReleaseTimeoutUs)
    {
        m_motionActive = false;
        out.syntheticRelease = true;
        out.anyEvent = true;
    }
    if (m_clickCandidateActive && timestampUs >= m_clickCandidateSinceUs &&
        (timestampUs - m_clickCandidateSinceUs) >= m_config.clickDebounceUs)
    {
        UpdateClickState(m_prevSample.clickHigh, timestampUs, out);
        out.delta.button_pressed = m_debouncedPressed;
    }
    out.motionActive = m_motionActive;
    return out;
}

bool HallTrackballDecoder::IsButtonPressed() const noexcept
{
    return m_debouncedPressed;
}

bool HallTrackballDecoder::IsMotionActive() const noexcept
{
    return m_motionActive;
}

std::uint32_t HallTrackballDecoder::RejectedCooldownEdges() const noexcept
{
    return m_rejectedCooldownEdges;
}

std::uint32_t HallTrackballDecoder::RejectedCrossAxisEdges() const noexcept
{
    return m_rejectedCrossAxisEdges;
}

bool HallTrackballDecoder::TryAcceptDirectionEdge(bool prevHigh, bool curHigh, AxisGroup axis,
                                                  std::uint64_t timestampUs,
                                                  std::uint64_t& lastPinEdgeUs) noexcept
{
    if (prevHigh == curHigh)
    {
        return false;
    }
    if (lastPinEdgeUs > 0U && timestampUs >= lastPinEdgeUs &&
        (timestampUs - lastPinEdgeUs) < m_config.axisCooldownUs)
    {
        ++m_rejectedCooldownEdges;
        return false;
    }
    if (m_lastAcceptedAxis != AxisGroup::None && m_lastAcceptedAxis != axis &&
        timestampUs >= m_lastAcceptedMotionUs &&
        (timestampUs - m_lastAcceptedMotionUs) < m_config.crossAxisLockoutUs)
    {
        ++m_rejectedCrossAxisEdges;
        return false;
    }

    lastPinEdgeUs = timestampUs;
    m_lastAcceptedMotionUs = timestampUs;
    m_lastAcceptedAxis = axis;
    return true;
}

void HallTrackballDecoder::UpdateClickState(bool clickHigh, std::uint64_t timestampUs,
                                            TrackballDecodeOutput& out) noexcept
{
    const bool rawPressed = m_config.clickActiveLow ? !clickHigh : clickHigh;
    if (rawPressed == m_debouncedPressed)
    {
        m_clickCandidateActive = false;
        m_pendingPressed = rawPressed;
        return;
    }

    if (!m_clickCandidateActive || m_pendingPressed != rawPressed)
    {
        m_clickCandidateActive = true;
        m_pendingPressed = rawPressed;
        m_clickCandidateSinceUs = timestampUs;
        if (m_config.clickDebounceUs > 0U)
        {
            return;
        }
    }

    if (timestampUs >= m_clickCandidateSinceUs &&
        (timestampUs - m_clickCandidateSinceUs) >= m_config.clickDebounceUs)
    {
        m_debouncedPressed = rawPressed;
        m_clickCandidateActive = false;
        if (rawPressed)
        {
            out.delta.click_press_edges = 1U;
        }
        else
        {
            out.delta.click_release_edges = 1U;
        }
        out.anyEvent = true;
    }
}

void HallTrackballDecoder::CommitDetentScaling(std::int32_t stepX, std::int32_t stepY,
                                               TrackballDecodeOutput& out) noexcept
{
    m_accumX += m_config.invertX ? -stepX : stepX;
    m_accumY += m_config.invertY ? -stepY : stepY;

    const auto divisor = static_cast<std::int32_t>(m_config.pulsesPerDetent);
    const std::int32_t emitX = m_accumX / divisor;
    const std::int32_t emitY = m_accumY / divisor;
    m_accumX %= divisor;
    m_accumY %= divisor;

    if (emitX != 0 || emitY != 0)
    {
        out.delta.delta_x = ClampDelta(emitX);
        out.delta.delta_y = ClampDelta(emitY);
        out.anyEvent = true;
    }
}

std::int8_t HallTrackballDecoder::ClampDelta(std::int32_t value) noexcept
{
    if (value > 127)
    {
        return 127;
    }
    if (value < -128)
    {
        return -128;
    }
    return static_cast<std::int8_t>(value);
}

} // namespace gbx::hardware::controllers
