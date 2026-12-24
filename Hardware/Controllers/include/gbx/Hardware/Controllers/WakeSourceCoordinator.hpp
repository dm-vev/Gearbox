#pragma once

#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/PowerRailLatch.hpp"

namespace gbx::hardware::controllers
{

// Logical wake trigger identifiers independent of board GPIO wiring.
enum class WakeTriggerId : std::uint8_t
{
    None = 0,
    RadioDio1 = 1,
    KeyboardIrq = 2,
    TrackballClick = 3,
    TouchIrq = 4,
    RtcTimer = 5,
};

// Board-supplied GPIO assignments and active polarity for wakeup routing.
// Set a GPIO pin to kUnmappedGpio (0xFF) if the board lacks that wake wire.
struct WakePinMapping
{
    static constexpr std::uint8_t kUnmappedGpio = 0xFFU;

    std::uint8_t radioDio1Gpio{45U};
    std::uint8_t keyboardIrqGpio{kUnmappedGpio};
    std::uint8_t trackballClickGpio{0U};
    std::uint8_t touchIrqGpio{16U};
    bool radioDio1ActiveHigh{true};
    bool keyboardIrqActiveHigh{false};
    bool trackballClickActiveHigh{false};
    bool touchIrqActiveHigh{false};
};

// Sleep policy and battery voltage thresholds governing wakeup veto behavior.
struct WakePolicyConfig
{
    bool enableRadioDio1{true};
    bool enableKeyboardIrq{true};
    bool enableTrackballClick{true};
    bool enableTouchIrq{false};
    bool preferExt0ForRadio{true};
    std::uint64_t rtcTimerUs{0U};
    std::uint16_t lowBatteryVetoMv{3'300U};
    std::uint16_t criticalShutdownMv{3'150U};
};

// Computed EXT0/EXT1 wake mask configuration and power-gate verdict.
struct WakeEvaluationResult
{
    abstract::BoardWakeupMaskConfig maskConfig{};
    bool sleepAllowed{true};
    bool lowBatteryVetoActive{false};
    bool criticalShutdownRequired{false};
    bool ext0Assigned{false};
    WakeTriggerId ext0AssignedTrigger{WakeTriggerId::None};
    std::uint8_t vetoedSourceCount{0U};
};

// Computes deterministic EXT0/EXT1 wakeup masks for radio DIO1, keyboard IRQ,
// trackball click, touch IRQ, and RTC timer with low-battery veto enforcement.
class WakeSourceCoordinator
{
public:
    WakeSourceCoordinator(const WakePinMapping& pins = {},
                          const WakePolicyConfig& policy = {}) noexcept;

    [[nodiscard]] foundation::Status ConfigurePins(const WakePinMapping& pins) noexcept;
    [[nodiscard]] foundation::Status ConfigurePolicy(const WakePolicyConfig& policy) noexcept;

    [[nodiscard]] WakePinMapping PinMapping() const noexcept;
    [[nodiscard]] WakePolicyConfig PolicyConfig() const noexcept;

    // Evaluates active wake sources under the given battery millivolt reading.
    // When batteryReadingValid is false, battery voltage veto checks are skipped.
    [[nodiscard]] WakeEvaluationResult Evaluate(std::uint16_t batteryMv,
                                                bool batteryReadingValid = true) const noexcept;

    // Identifies the highest-priority wake trigger matching latched hardware flags.
    [[nodiscard]] WakeTriggerId DecodeWakeCause(const abstract::BoardWakeupMaskConfig& maskConfig,
                                                abstract::BoardWakeSourceMask latchedSources,
                                                std::uint64_t latchedExt1Mask) const noexcept;

private:
    struct CandidatePin
    {
        WakeTriggerId trigger{WakeTriggerId::None};
        std::uint8_t gpio{WakePinMapping::kUnmappedGpio};
        bool activeHigh{false};
        bool enabled{false};
    };

    [[nodiscard]] static bool IsValidGpioPin(std::uint8_t gpio) noexcept;
    void AssignWakeMasks(const CandidatePin& radio, const CandidatePin& trackball,
                         const CandidatePin& keyboard, const CandidatePin& touch,
                         WakeEvaluationResult& result) const noexcept;

    WakePinMapping m_pins{};
    WakePolicyConfig m_policy{};
};

} // namespace gbx::hardware::controllers
