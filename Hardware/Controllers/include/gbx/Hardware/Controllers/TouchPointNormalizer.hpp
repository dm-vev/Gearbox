/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Controllers
 * Module: GbxHardwareControllers
 * File:   TouchPointNormalizer.hpp
 *
 * Multi-touch coordinate calibration (axis swap, flip, scale, clamp) and
 * per-pointer lifecycle phase tracking (`Began`, `Moved`, `Stationary`, `Ended`)
 * for capacitive touch panels.
 *
 * Invariants:
 *   - Fixed tracking table bounded by `abstract::kMaxTouchContacts`; zero heap.
 *   - Coordinates are clamped strictly to `[0, displayWidth - 1] x [0, displayHeight - 1]`.
 *
 * Concurrency:
 *   - Caller-serialized frame processing; no internal locking.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/InputDevices.hpp"

namespace gbx::hardware::controllers
{

/// @brief Coordinate transform and contact phase tracking settings for capacitive touch glass.
struct TouchCalibrationConfig
{
    std::uint16_t rawMaxX{320U};             ///< Sensor horizontal resolution before scaling.
    std::uint16_t rawMaxY{240U};             ///< Sensor vertical resolution before scaling.
    std::uint16_t displayWidth{320U};        ///< Target display width in pixels.
    std::uint16_t displayHeight{240U};       ///< Target display height in pixels.
    bool swapAxes{false};                    ///< Swap raw X/Y axes (portrait-to-landscape).
    bool flipX{false};                       ///< Mirror resulting X coordinate.
    bool flipY{false};                       ///< Mirror resulting Y coordinate.
    bool scaleToDisplay{false};              ///< Scale raw range linearly to display extent.
    std::uint16_t stationaryTolerancePx{1U}; ///< Dead-zone radius for `Stationary` phase.
};

/// @brief Display-space touch coordinates clamped to `[0, width-1] x [0, height-1]`.
struct NormalizedTouchCoords
{
    std::uint16_t x{0U}; ///< Normalized horizontal pixel coordinate.
    std::uint16_t y{0U}; ///< Normalized vertical pixel coordinate.
};

/// @brief Normalizes raw multi-touch coordinates and tracks contact lifecycle phases.
class TouchPointNormalizer
{
public:
    static constexpr std::uint16_t kDefaultDisplayWidth = 320U;
    static constexpr std::uint16_t kDefaultDisplayHeight = 240U;

    /// @brief Constructs a normalizer using `config`.
    explicit TouchPointNormalizer(const TouchCalibrationConfig& config = {}) noexcept;

    /// @brief Validates and installs a new calibration configuration, resetting tracking.
    [[nodiscard]] foundation::Status Configure(const TouchCalibrationConfig& config) noexcept;

    /// @brief Returns the active calibration settings.
    [[nodiscard]] TouchCalibrationConfig Config() const noexcept;

    /// @brief Applies swap/scale/clamp/flip to a single raw sensor coordinate pair.
    [[nodiscard]] foundation::Expected<NormalizedTouchCoords>
    NormalizePoint(std::uint16_t rawX, std::uint16_t rawY) const noexcept;

    /// @brief Transforms a full frame of raw contacts and appends `Ended` events for lifts.
    /// @param rawContacts   Input raw touch contacts from controller read.
    /// @param outNormalized Output buffer receiving active and newly ended contacts.
    /// @return Number of normalized events written, or error if output span is too small.
    [[nodiscard]] foundation::Expected<std::size_t>
    ProcessFrame(std::span<const abstract::RawTouchPoint> rawContacts,
                 std::span<abstract::RawTouchPoint> outNormalized) noexcept;

    /// @brief Returns the number of contacts currently held down.
    [[nodiscard]] std::size_t ActiveContactCount() const noexcept;

    /// @brief Clears all tracked contact state.
    void Reset() noexcept;

private:
    struct TrackedContact
    {
        std::uint8_t pointerId{0U};
        std::uint16_t lastX{0U};
        std::uint16_t lastY{0U};
        std::uint16_t lastWeight{0U};
        bool active{false};
    };

    [[nodiscard]] std::int32_t FindTrackedIndex(std::uint8_t pointerId) const noexcept;
    [[nodiscard]] static std::uint16_t AbsDiff(std::uint16_t a, std::uint16_t b) noexcept;
    [[nodiscard]] static std::uint16_t ScaleClamp(std::uint16_t value, std::uint16_t rawMax,
                                                  std::uint16_t targetExtent,
                                                  bool doScale) noexcept;

    TouchCalibrationConfig m_config{};
    std::array<TrackedContact, abstract::kMaxTouchContacts> m_tracked{};
};

} // namespace gbx::hardware::controllers
