/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   GnssStreamBridge.cpp
 *
 * Portable GNSS fix-source adapter forwarding validated fixes to `NavigationBroker`.
 */

#include "gbx/Environment/NavigationService/GnssStreamBridge.hpp"

namespace gbx::environment::navigation_service
{

GnssStreamBridge::GnssStreamBridge(NavigationBroker& broker) noexcept
    : m_broker(broker)
{
}

void GnssStreamBridge::AttachSource(GnssFixSource source) noexcept
{
    m_source = source;
}

foundation::Status GnssStreamBridge::PollLatestFix(std::uint64_t nowMs) noexcept
{
    if (m_source.pollFix == nullptr)
    {
        return foundation::StatusCode::InvalidState;
    }
    api::navigation::GnssBridgeFix fix{};
    const foundation::Status pollSt = m_source.pollFix(m_source.context, fix);
    if (!pollSt.is_ok())
    {
        return pollSt;
    }
    return IngestFix(fix, nowMs);
}

foundation::Status GnssStreamBridge::IngestFix(const api::navigation::GnssBridgeFix& fix,
                                               std::uint64_t nowMs) noexcept
{
    if (!fix.valid)
    {
        m_rejectedFixes += 1U;
        return foundation::StatusCode::InvalidArgument;
    }
    GnssFixSample sample{};
    sample.position.latE7 = fix.latitudeE7;
    sample.position.lonE7 = fix.longitudeE7;
    sample.position.altMm = fix.altitudeMm;
    sample.position.hasAltitude = (fix.fixDimension >= 3U);
    sample.fixTimestampMs = (fix.monotonicMs > 0ULL) ? fix.monotonicMs : nowMs;
    sample.hdopHundredths = fix.hdopHundredths;
    sample.satellitesUsed = fix.satellitesUsed;
    sample.valid = true;

    const foundation::Status st = m_broker.UpdateFix(sample);
    if (!st.is_ok())
    {
        m_rejectedFixes += 1U;
        return st;
    }
    m_acceptedFixes += 1U;
    if (fix.utcUnixSeconds > 0LL)
    {
        m_latestUtcSeconds = fix.utcUnixSeconds;
    }
    return foundation::Status::ok();
}

} // namespace gbx::environment::navigation_service
