/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   GpxTrackLogger.hpp
 *
 * Streaming GPX 1.1 XML track logger targeting `/sd/maps/tracks/` files with
 * XML entity escaping, multi-segment pause/resume, cumulative distance/ascent,
 * and periodic checkpoint syncing.
 *
 * Invariants:
 *   - Pure Layer 3 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Zero heap allocation; emits well-formed GPX 1.1 XML through `GpxOutputSink`.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Environment/NavigationService/NavigationBroker.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::navigation_service
{

/// @brief Portable append/sync sink for streaming GPX XML output (Host or `/sd` FAT32).
struct GpxOutputSink
{
    void* context{nullptr};
    foundation::Status (*append)(void* ctx, std::span<const std::uint8_t> data) noexcept {nullptr};
    foundation::Status (*sync)(void* ctx) noexcept {nullptr};
};

/// @brief Cumulative summary metrics for an active or finalized GPX track.
struct GpxTrackStats
{
    std::uint32_t pointCount{0U};
    std::uint32_t segmentCount{0U};
    double totalDistanceMeters{0.0};
    double totalAscentMeters{0.0};
    bool recording{false};
    bool paused{false};
};

/// @brief Crash-safe streaming GPX 1.1 expedition track writer.
class GpxTrackLogger
{
public:
    static constexpr std::string_view kDefaultTracksDir = "/sd/maps/tracks";

    GpxTrackLogger() noexcept = default;

    /// @brief Opens a new GPX 1.1 document and starts the first `<trkseg>`.
    [[nodiscard]] foundation::Status StartTrack(std::string_view filePath,
                                                std::string_view trackName,
                                                const GpxOutputSink& sink,
                                                std::uint32_t checkpointEveryPoints = 10U) noexcept;

    /// @brief Appends one validated fix point to the active `<trkseg>`.
    [[nodiscard]] foundation::Status AppendPoint(const GeoPointE7& point,
                                                 std::int64_t utcUnixSeconds = 0LL,
                                                 std::uint16_t hdopHundredths = 0U) noexcept;

    /// @brief Closes the current `<trkseg>` and syncs buffered bytes to storage.
    [[nodiscard]] foundation::Status PauseSegment() noexcept;

    /// @brief Re-opens a fresh `<trkseg>` after a pause.
    [[nodiscard]] foundation::Status ResumeNewSegment() noexcept;

    /// @brief Closes open tags, emits `</gpx>`, syncs storage, and returns summary stats.
    [[nodiscard]] foundation::Expected<GpxTrackStats> Finalize() noexcept;

    [[nodiscard]] bool IsActive() const noexcept { return m_active; }
    [[nodiscard]] std::string_view ActivePath() const noexcept { return m_activePath.view(); }
    [[nodiscard]] GpxTrackStats Stats() const noexcept { return m_stats; }

private:
    [[nodiscard]] foundation::Status WriteText(std::string_view text) noexcept;
    [[nodiscard]] foundation::Status WriteXmlEscaped(std::string_view text) noexcept;
    [[nodiscard]] foundation::Status WriteScaledInt(std::int32_t value,
                                                    std::uint8_t fracDigits) noexcept;
    [[nodiscard]] foundation::Status WriteIso8601Utc(std::int64_t unixSec) noexcept;
    [[nodiscard]] foundation::Status WritePointTag(std::string_view tag, std::int32_t scaled,
                                                   std::uint8_t fracDigits) noexcept;
    [[nodiscard]] foundation::Status RecordPointStats(const GeoPointE7& point) noexcept;

    GpxOutputSink m_sink{};
    foundation::StaticString<96U> m_activePath{};
    GeoPointE7 m_lastPoint{};
    bool m_hasLastPoint{false};
    bool m_active{false};
    bool m_segmentOpen{false};
    std::uint32_t m_checkpointInterval{10U};
    std::uint32_t m_pointsSinceCheckpoint{0U};
    GpxTrackStats m_stats{};
};

} // namespace gbx::environment::navigation_service
