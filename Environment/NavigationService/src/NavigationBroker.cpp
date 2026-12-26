/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   NavigationBroker.cpp
 *
 * Implementation of GNSS freshness gating, spherical Haversine distance and
 * initial bearing math, and privacy-preserving coordinate rounding.
 */
#include "gbx/Environment/NavigationService/NavigationBroker.hpp"

#include <cmath>
#include <numbers>

namespace gbx::environment::navigation_service
{

namespace
{

constexpr double kE7Scale = 10000000.0;
constexpr double kDegToRad = std::numbers::pi / 180.0;
constexpr double kRadToDeg = 180.0 / std::numbers::pi;

[[nodiscard]] double DegreesFromE7(std::int32_t valueE7) noexcept
{
    return static_cast<double>(valueE7) / kE7Scale;
}

} // namespace

NavigationBroker::NavigationBroker(NavigationConfig config) noexcept
    : m_config(config)
{
    if (m_config.expiredThresholdMs < m_config.staleThresholdMs)
    {
        m_config.expiredThresholdMs = m_config.staleThresholdMs;
    }
}

foundation::Status NavigationBroker::UpdateFix(const GnssFixSample& sample) noexcept
{
    if (!sample.valid || !sample.position.IsValid())
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (m_hasFix && sample.fixTimestampMs < m_latestFix.fixTimestampMs)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_latestFix = sample;
    m_hasFix = true;
    return foundation::Status::ok();
}

void NavigationBroker::ClearFix() noexcept
{
    m_latestFix = GnssFixSample{};
    m_hasFix = false;
}

FixFreshness NavigationBroker::EvaluateFreshness(std::uint64_t nowMs) const noexcept
{
    if (!m_hasFix || !m_latestFix.valid)
    {
        return FixFreshness::NoFix;
    }
    if (nowMs < m_latestFix.fixTimestampMs)
    {
        return FixFreshness::Fresh;
    }
    const std::uint64_t ageMs = nowMs - m_latestFix.fixTimestampMs;
    if (ageMs >= m_config.expiredThresholdMs)
    {
        return FixFreshness::Expired;
    }
    if (ageMs >= m_config.staleThresholdMs)
    {
        return FixFreshness::Stale;
    }
    return FixFreshness::Fresh;
}

foundation::Expected<GnssFixSample> NavigationBroker::LatestFix() const noexcept
{
    if (!m_hasFix || !m_latestFix.valid)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    return m_latestFix;
}

foundation::Expected<GeoPointE7>
NavigationBroker::PrepareMeshBroadcastPosition(std::uint64_t nowMs,
                                               PrivacyPrecision precision) const noexcept
{
    const FixFreshness freshness = EvaluateFreshness(nowMs);
    if (freshness == FixFreshness::NoFix)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    if (freshness == FixFreshness::Expired)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::TimedOut});
    }
    return RoundForPrivacy(m_latestFix.position, precision);
}

foundation::Expected<double>
NavigationBroker::HaversineDistanceMeters(const GeoPointE7& from, const GeoPointE7& to) noexcept
{
    if (!from.IsValid() || !to.IsValid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const double lat1 = DegreesFromE7(from.latE7) * kDegToRad;
    const double lat2 = DegreesFromE7(to.latE7) * kDegToRad;
    const double dLat = lat2 - lat1;
    const double dLon = (DegreesFromE7(to.lonE7) - DegreesFromE7(from.lonE7)) * kDegToRad;

    const double sinHalfLat = std::sin(dLat * 0.5);
    const double sinHalfLon = std::sin(dLon * 0.5);
    const double a =
        sinHalfLat * sinHalfLat + std::cos(lat1) * std::cos(lat2) * sinHalfLon * sinHalfLon;
    // Clamp against floating-point overshoot so std::asin never yields NaN.
    const double clampedA = (a < 0.0) ? 0.0 : ((a > 1.0) ? 1.0 : a);
    const double centralAngle = 2.0 * std::asin(std::sqrt(clampedA));
    return kEarthRadiusMeters * centralAngle;
}

foundation::Expected<double> NavigationBroker::InitialBearingDegrees(const GeoPointE7& from,
                                                                     const GeoPointE7& to) noexcept
{
    if (!from.IsValid() || !to.IsValid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (from.latE7 == to.latE7 && from.lonE7 == to.lonE7)
    {
        return 0.0;
    }
    const double lat1 = DegreesFromE7(from.latE7) * kDegToRad;
    const double lat2 = DegreesFromE7(to.latE7) * kDegToRad;
    const double dLon = (DegreesFromE7(to.lonE7) - DegreesFromE7(from.lonE7)) * kDegToRad;

    const double y = std::sin(dLon) * std::cos(lat2);
    const double x =
        std::cos(lat1) * std::sin(lat2) - std::sin(lat1) * std::cos(lat2) * std::cos(dLon);
    double bearing = std::atan2(y, x) * kRadToDeg;
    if (bearing < 0.0)
    {
        bearing += 360.0;
    }
    if (bearing >= 360.0)
    {
        bearing = 0.0;
    }
    return bearing;
}

foundation::Expected<GeoPointE7>
NavigationBroker::RoundForPrivacy(const GeoPointE7& point, PrivacyPrecision precision) noexcept
{
    if (!point.IsValid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::int32_t step = GridStepForPrecision(precision);
    if (step == 0)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    GeoPointE7 out{};
    out.latE7 = RoundToStep(point.latE7, step, GeoPointE7::kMinLatE7, GeoPointE7::kMaxLatE7);
    out.lonE7 = RoundToStep(point.lonE7, step, GeoPointE7::kMinLonE7, GeoPointE7::kMaxLonE7);
    // Strip altitude when privacy rounding is enabled to avoid leaking elevation.
    if (precision == PrivacyPrecision::Exact)
    {
        out.altMm = point.altMm;
        out.hasAltitude = point.hasAltitude;
    }
    return out;
}

std::int32_t NavigationBroker::GridStepForPrecision(PrivacyPrecision precision) noexcept
{
    switch (precision)
    {
    case PrivacyPrecision::Exact:
        return 1;
    case PrivacyPrecision::Coarse100m:
        return 10000;
    case PrivacyPrecision::Neighborhood1km:
        return 100000;
    case PrivacyPrecision::Regional10km:
        return 1000000;
    }
    return 0;
}

std::int32_t NavigationBroker::RoundToStep(std::int32_t value, std::int32_t step,
                                           std::int32_t minBound, std::int32_t maxBound) noexcept
{
    if (step <= 1)
    {
        return value;
    }
    const std::int64_t s = static_cast<std::int64_t>(step);
    const std::int64_t half = s / 2LL;
    const std::int64_t v = static_cast<std::int64_t>(value);
    const std::int64_t rounded = (v >= 0LL) ? (((v + half) / s) * s) : (((v - half) / s) * s);
    if (rounded < minBound)
    {
        return minBound;
    }
    if (rounded > maxBound)
    {
        return maxBound;
    }
    return static_cast<std::int32_t>(rounded);
}

} // namespace gbx::environment::navigation_service
