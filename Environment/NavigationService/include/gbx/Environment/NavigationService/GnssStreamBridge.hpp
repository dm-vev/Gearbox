/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   GnssStreamBridge.hpp
 *
 * Portable bridge coupling any Layer 1 GNSS receiver adapter to `NavigationBroker`
 * without leaking `Hardware/` headers into Layer 3 `Environment/`.
 *
 * Invariants:
 *   - Pure Layer 3 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Zero heap allocation; tracks ingested fix counts and rejected samples.
 */

#pragma once

#include <cstdint>

#include "gbx/Api/Navigation/GbtTileContract.hpp"
#include "gbx/Environment/NavigationService/NavigationBroker.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::navigation_service
{

/// @brief Portable callback source pumping raw GNSS fixes into `NavigationBroker`.
struct GnssFixSource
{
    void* context{nullptr};
    foundation::Status (*pollFix)(void* ctx,
                                  api::navigation::GnssBridgeFix& outFix) noexcept {nullptr};
};

/// @brief Adapts a `GnssFixSource` into `NavigationBroker` updates and freshness checks.
class GnssStreamBridge
{
public:
    explicit GnssStreamBridge(NavigationBroker& broker) noexcept;

    /// @brief Binds a non-owning portable GNSS fix source callback.
    void AttachSource(GnssFixSource source) noexcept;

    /// @brief Polls the attached source once and forwards valid fixes into `NavigationBroker`.
    [[nodiscard]] foundation::Status PollLatestFix(std::uint64_t nowMs) noexcept;

    /// @brief Directly ingests a `GnssBridgeFix` snapshot into the bound `NavigationBroker`.
    [[nodiscard]] foundation::Status IngestFix(const api::navigation::GnssBridgeFix& fix,
                                               std::uint64_t nowMs) noexcept;

    [[nodiscard]] std::uint32_t AcceptedFixCount() const noexcept { return m_acceptedFixes; }
    [[nodiscard]] std::uint32_t RejectedFixCount() const noexcept { return m_rejectedFixes; }
    [[nodiscard]] std::int64_t LatestUtcSeconds() const noexcept { return m_latestUtcSeconds; }
    [[nodiscard]] bool HasSource() const noexcept { return m_source.pollFix != nullptr; }

private:
    NavigationBroker& m_broker;
    GnssFixSource m_source{};
    std::uint32_t m_acceptedFixes{0U};
    std::uint32_t m_rejectedFixes{0U};
    std::int64_t m_latestUtcSeconds{0LL};
};

} // namespace gbx::environment::navigation_service
