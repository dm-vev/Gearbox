#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Hardware/Controllers/WakeSourceCoordinator.hpp"

namespace gbx::devices::lilygo_tdeck_plus
{

// Static GPIO wiring table for LilyGO T-Deck Plus (ESP32-S3, 16MB Flash, 8MB PSRAM).
struct TDeckPlusPinTable
{
    std::uint8_t peripheralPowerOnGpio{10U};
    std::uint8_t spiSckGpio{40U};
    std::uint8_t spiMosiGpio{41U};
    std::uint8_t spiMisoGpio{38U};
    std::uint8_t displayCsGpio{12U};
    std::uint8_t displayDcGpio{11U};
    std::uint8_t displayBacklightGpio{42U};
    std::uint8_t microSdCsGpio{39U};
    std::uint8_t loraCsGpio{9U};
    std::uint8_t loraBusyGpio{13U};
    std::uint8_t loraResetGpio{17U};
    std::uint8_t loraDio1IrqGpio{45U};
    std::uint8_t i2cSdaGpio{18U};
    std::uint8_t i2cSclGpio{8U};
    std::uint8_t touchIrqGpio{16U};
    std::uint8_t trackballUpGpio{3U};
    std::uint8_t trackballDownGpio{15U};
    std::uint8_t trackballLeftGpio{1U};
    std::uint8_t trackballRightGpio{2U};
    std::uint8_t trackballClickGpio{0U};
    std::uint8_t gnssUartRxGpio{44U};
    std::uint8_t gnssUartTxGpio{43U};
    std::uint8_t i2sBclkGpio{7U};
    std::uint8_t i2sLrclkGpio{5U};
    std::uint8_t i2sDoutGpio{6U};
    std::uint8_t batteryAdcGpio{4U};
};

// Hardware peripheral capability table distinguishing T-Deck Plus from sibling revisions.
struct TDeckPlusCapabilities
{
    std::uint16_t displayWidthPx{320U};
    std::uint16_t displayHeightPx{240U};
    std::uint8_t internalFlashMegabytes{16U};
    std::uint8_t externalPsramMegabytes{8U};
    std::uint8_t keyboardKeyCount{35U};
    std::uint8_t maxTouchContacts{5U};
    std::uint16_t nominalBatteryMah{2'000U};
    bool hasSt7789Display{true};
    bool hasGt911Touch{true};
    bool hasQwertyKeyboard{true};
    bool hasHallTrackball{true};
    bool hasSx1262Lora{true};
    bool hasMicroSdSlot{true};
    bool hasI2sAudio{true};
    bool hasGnssReceiver{true};
    bool hasIntegratedBattery{true};
    bool hasBatteryAdcMonitor{true};
};

// Zero-heap static board profile provider for LilyGO T-Deck Plus.
class TDeckPlusBoardProfile
{
public:
    static constexpr std::uint32_t kProfileSchemaVersion = 1U;
    static constexpr std::uint8_t kUnmappedGpio = 0xFFU;
    static constexpr std::uint8_t kKeyboardI2cAddress = 0x55U;
    static constexpr std::uint8_t kTouchI2cAddress = 0x5DU;
    static constexpr std::size_t kEncodedSummaryBytes = 40U;

    [[nodiscard]] static std::string_view BoardName() noexcept;
    [[nodiscard]] static std::string_view BoardRevision() noexcept;
    [[nodiscard]] static const TDeckPlusPinTable& Pins() noexcept;
    [[nodiscard]] static const TDeckPlusCapabilities& Capabilities() noexcept;
    [[nodiscard]] static hardware::controllers::WakePinMapping BuildWakePinMapping() noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeSummary(std::span<std::uint8_t> destination) noexcept;
    [[nodiscard]] static foundation::Expected<std::uint32_t> ComputeSummaryCrc32() noexcept;
};

} // namespace gbx::devices::lilygo_tdeck_plus
