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

// Coordinate transform and contact phase tracking settings for capacitive touch glass.
struct TouchCalibrationConfig
{
    std::uint16_t rawMaxX{320U};
    std::uint16_t rawMaxY{240U};
    std::uint16_t displayWidth{320U};
    std::uint16_t displayHeight{240U};
    bool swapAxes{false};
    bool flipX{false};
    bool flipY{false};
    bool scaleToDisplay{false};
    std::uint16_t stationaryTolerancePx{1U};
};

// Display-space touch coordinates clamped to [0, width-1] x [0, height-1].
struct NormalizedTouchCoords
{
    std::uint16_t x{0U};
    std::uint16_t y{0U};
};

// Normalizes raw multi-touch coordinates to landscape 320x240 display space with
// axis swap/flip/clamp and tracks per-pointer contact lifecycle phases.
class TouchPointNormalizer
{
public:
    static constexpr std::uint16_t kDefaultDisplayWidth = 320U;
    static constexpr std::uint16_t kDefaultDisplayHeight = 240U;

    explicit TouchPointNormalizer(const TouchCalibrationConfig& config = {}) noexcept;

    [[nodiscard]] foundation::Status Configure(const TouchCalibrationConfig& config) noexcept;
    [[nodiscard]] TouchCalibrationConfig Config() const noexcept;

    [[nodiscard]] foundation::Expected<NormalizedTouchCoords>
    NormalizePoint(std::uint16_t rawX, std::uint16_t rawY) const noexcept;

    // Transforms a full frame of raw contacts and appends Ended events for pointers
    // that were active in the prior frame but are absent or released in this frame.
    [[nodiscard]] foundation::Expected<std::size_t>
    ProcessFrame(std::span<const abstract::RawTouchPoint> rawContacts,
                 std::span<abstract::RawTouchPoint> outNormalized) noexcept;

    [[nodiscard]] std::size_t ActiveContactCount() const noexcept;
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
