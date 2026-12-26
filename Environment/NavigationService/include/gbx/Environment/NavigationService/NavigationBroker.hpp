/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   NavigationBroker.hpp
 *
 * GNSS fix freshness tracker, Haversine distance/bearing calculator, and
 * privacy precision rounder for mesh position broadcasts. Zero heap.
 */
#pragma once

#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::navigation_service
{

/// Age classification of the most recently accepted GNSS fix.
enum class FixFreshness : std::uint8_t
{
    NoFix = 0U,
    Fresh = 1U,
    Stale = 2U,
    Expired = 3U,
};

/// Grid rounding level applied before broadcasting coordinates over mesh.
enum class PrivacyPrecision : std::uint8_t
{
    Exact = 0U,
    Coarse100m = 1U,
    Neighborhood1km = 2U,
    Regional10km = 3U,
};

/// Fixed-point geographic coordinate encoded in 1e-7 degree units.
struct GeoPointE7
{
    static constexpr std::int32_t kMinLatE7 = -900000000;
    static constexpr std::int32_t kMaxLatE7 = 900000000;
    static constexpr std::int32_t kMinLonE7 = -1800000000;
    static constexpr std::int32_t kMaxLonE7 = 1800000000;

    std::int32_t latE7{0};
    std::int32_t lonE7{0};
    std::int32_t altMm{0};
    bool hasAltitude{false};

    [[nodiscard]] constexpr bool IsValid() const noexcept
    {
        return latE7 >= kMinLatE7 && latE7 <= kMaxLatE7 && lonE7 >= kMinLonE7 && lonE7 <= kMaxLonE7;
    }
};

/// Single timestamped GNSS fix sample accepted by NavigationBroker.
struct GnssFixSample
{
    GeoPointE7 position{};
    std::uint64_t fixTimestampMs{0ULL};
    std::uint16_t hdopHundredths{0U};
    std::uint8_t satellitesUsed{0U};
    bool valid{false};
};

/// Freshness timeout thresholds for GNSS fix evaluation.
struct NavigationConfig
{
    std::uint64_t staleThresholdMs{5000ULL};
    std::uint64_t expiredThresholdMs{30000ULL};
};

/// GNSS fix freshness tracker, Haversine distance/bearing calculator, and privacy
/// precision rounder for mesh position broadcasts.
class NavigationBroker
{
public:
    static constexpr double kEarthRadiusMeters = 6371000.0;

    explicit NavigationBroker(NavigationConfig config = {}) noexcept;

    [[nodiscard]] foundation::Status UpdateFix(const GnssFixSample& sample) noexcept;
    void ClearFix() noexcept;

    [[nodiscard]] FixFreshness EvaluateFreshness(std::uint64_t nowMs) const noexcept;
    [[nodiscard]] foundation::Expected<GnssFixSample> LatestFix() const noexcept;
    [[nodiscard]] foundation::Expected<GeoPointE7>
    PrepareMeshBroadcastPosition(std::uint64_t nowMs, PrivacyPrecision precision) const noexcept;

    [[nodiscard]] static foundation::Expected<double>
    HaversineDistanceMeters(const GeoPointE7& from, const GeoPointE7& to) noexcept;
    [[nodiscard]] static foundation::Expected<double>
    InitialBearingDegrees(const GeoPointE7& from, const GeoPointE7& to) noexcept;
    [[nodiscard]] static foundation::Expected<GeoPointE7>
    RoundForPrivacy(const GeoPointE7& point, PrivacyPrecision precision) noexcept;

private:
    [[nodiscard]] static std::int32_t GridStepForPrecision(PrivacyPrecision precision) noexcept;
    [[nodiscard]] static std::int32_t RoundToStep(std::int32_t value, std::int32_t step,
                                                  std::int32_t minBound,
                                                  std::int32_t maxBound) noexcept;

    NavigationConfig m_config{};
    GnssFixSample m_latestFix{};
    bool m_hasFix{false};
};

} // namespace gbx::environment::navigation_service
