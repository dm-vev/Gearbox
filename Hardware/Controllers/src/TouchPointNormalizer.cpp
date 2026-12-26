/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   TouchPointNormalizer.cpp
 *
 * Implementation of multi-touch coordinate normalization (swap, scale, clamp,
 * flip) and per-pointer contact lifecycle phase tracking.
 */

#include "gbx/Hardware/Controllers/TouchPointNormalizer.hpp"

namespace gbx::hardware::controllers
{

TouchPointNormalizer::TouchPointNormalizer(const TouchCalibrationConfig& config) noexcept
    : m_config(config)
{
}

foundation::Status TouchPointNormalizer::Configure(const TouchCalibrationConfig& config) noexcept
{
    if (config.displayWidth == 0U || config.displayHeight == 0U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (config.scaleToDisplay && (config.rawMaxX == 0U || config.rawMaxY == 0U))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_config = config;
    Reset();
    return foundation::Status::ok();
}

TouchCalibrationConfig TouchPointNormalizer::Config() const noexcept
{
    return m_config;
}

foundation::Expected<NormalizedTouchCoords>
TouchPointNormalizer::NormalizePoint(std::uint16_t rawX, std::uint16_t rawY) const noexcept
{
    if (m_config.displayWidth == 0U || m_config.displayHeight == 0U)
    {
        return foundation::Status{foundation::StatusCode::InvalidState};
    }
    if (m_config.scaleToDisplay && (m_config.rawMaxX == 0U || m_config.rawMaxY == 0U))
    {
        return foundation::Status{foundation::StatusCode::InvalidState};
    }

    const std::uint16_t axisX = m_config.swapAxes ? rawY : rawX;
    const std::uint16_t axisY = m_config.swapAxes ? rawX : rawY;
    const std::uint16_t maxX = m_config.swapAxes ? m_config.rawMaxY : m_config.rawMaxX;
    const std::uint16_t maxY = m_config.swapAxes ? m_config.rawMaxX : m_config.rawMaxY;

    std::uint16_t normX = ScaleClamp(axisX, maxX, m_config.displayWidth, m_config.scaleToDisplay);
    std::uint16_t normY = ScaleClamp(axisY, maxY, m_config.displayHeight, m_config.scaleToDisplay);

    if (m_config.flipX)
    {
        normX = static_cast<std::uint16_t>((m_config.displayWidth - 1U) - normX);
    }
    if (m_config.flipY)
    {
        normY = static_cast<std::uint16_t>((m_config.displayHeight - 1U) - normY);
    }
    return NormalizedTouchCoords{normX, normY};
}

foundation::Expected<std::size_t>
TouchPointNormalizer::ProcessFrame(std::span<const abstract::RawTouchPoint> rawContacts,
                                   std::span<abstract::RawTouchPoint> outNormalized) noexcept
{
    std::array<bool, abstract::kMaxTouchContacts> seenPrev{};
    std::array<TrackedContact, abstract::kMaxTouchContacts> nextTracked{};
    std::size_t nextCount = 0U;
    std::size_t outCount = 0U;

    for (const abstract::RawTouchPoint& raw : rawContacts)
    {
        if (!raw.touching)
        {
            continue;
        }
        const auto normOrErr = NormalizePoint(raw.x, raw.y);
        if (!normOrErr.has_value())
        {
            return normOrErr.error();
        }
        if (outCount >= outNormalized.size())
        {
            return foundation::Status{foundation::StatusCode::BufferTooSmall};
        }

        const NormalizedTouchCoords coords = normOrErr.value();
        const std::int32_t prevIndex = FindTrackedIndex(raw.pointer_id);
        auto phase = abstract::TouchContactPhase::Began;
        if (prevIndex >= 0)
        {
            const auto idx = static_cast<std::size_t>(prevIndex);
            seenPrev[idx] = true;
            const std::uint16_t dx = AbsDiff(coords.x, m_tracked[idx].lastX);
            const std::uint16_t dy = AbsDiff(coords.y, m_tracked[idx].lastY);
            const bool stationary =
                (dx <= m_config.stationaryTolerancePx && dy <= m_config.stationaryTolerancePx);
            phase = stationary ? abstract::TouchContactPhase::Stationary
                               : abstract::TouchContactPhase::Moved;
        }

        abstract::RawTouchPoint emitted{};
        emitted.x = coords.x;
        emitted.y = coords.y;
        emitted.pointer_id = raw.pointer_id;
        emitted.touching = true;
        emitted.contact_diameter_or_weight = raw.contact_diameter_or_weight;
        emitted.phase = phase;
        outNormalized[outCount++] = emitted;

        if (nextCount < nextTracked.size())
        {
            nextTracked[nextCount++] = TrackedContact{raw.pointer_id, coords.x, coords.y,
                                                      raw.contact_diameter_or_weight, true};
        }
    }

    for (std::size_t i = 0U; i < m_tracked.size(); ++i)
    {
        if (!m_tracked[i].active || seenPrev[i])
        {
            continue;
        }
        if (outCount >= outNormalized.size())
        {
            return foundation::Status{foundation::StatusCode::BufferTooSmall};
        }
        abstract::RawTouchPoint ended{};
        ended.x = m_tracked[i].lastX;
        ended.y = m_tracked[i].lastY;
        ended.pointer_id = m_tracked[i].pointerId;
        ended.touching = false;
        ended.contact_diameter_or_weight = m_tracked[i].lastWeight;
        ended.phase = abstract::TouchContactPhase::Ended;
        outNormalized[outCount++] = ended;
    }

    m_tracked = nextTracked;
    return outCount;
}

std::size_t TouchPointNormalizer::ActiveContactCount() const noexcept
{
    std::size_t count = 0U;
    for (const TrackedContact& contact : m_tracked)
    {
        if (contact.active)
        {
            ++count;
        }
    }
    return count;
}

void TouchPointNormalizer::Reset() noexcept
{
    m_tracked = {};
}

std::int32_t TouchPointNormalizer::FindTrackedIndex(std::uint8_t pointerId) const noexcept
{
    for (std::size_t i = 0U; i < m_tracked.size(); ++i)
    {
        if (m_tracked[i].active && m_tracked[i].pointerId == pointerId)
        {
            return static_cast<std::int32_t>(i);
        }
    }
    return -1;
}

std::uint16_t TouchPointNormalizer::AbsDiff(std::uint16_t a, std::uint16_t b) noexcept
{
    return (a >= b) ? static_cast<std::uint16_t>(a - b) : static_cast<std::uint16_t>(b - a);
}

std::uint16_t TouchPointNormalizer::ScaleClamp(std::uint16_t value, std::uint16_t rawMax,
                                               std::uint16_t targetExtent, bool doScale) noexcept
{
    const auto maxCoord = static_cast<std::uint32_t>(targetExtent - 1U);
    std::uint32_t scaled = value;
    if (doScale && rawMax > 1U)
    {
        const std::uint32_t clampedRaw = (value >= rawMax) ? (rawMax - 1U) : value;
        scaled = (clampedRaw * maxCoord) / static_cast<std::uint32_t>(rawMax - 1U);
    }
    if (scaled > maxCoord)
    {
        return static_cast<std::uint16_t>(maxCoord);
    }
    return static_cast<std::uint16_t>(scaled);
}

} // namespace gbx::hardware::controllers
