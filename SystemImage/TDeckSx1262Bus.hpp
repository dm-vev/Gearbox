// Layer: System Image — board wiring and SPI2 transport.
#pragma once
#include "gbx/Hardware/Realizations/Esp32S3Spi2BusArbiter.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Sx1262Transceiver.hpp"
namespace gbx::system_image
{
/// @brief LilyGO T-Deck Plus SX1262 GPIO wiring (outside reserved GPIO 26..37).
struct TDeckLoraPins
{
    static constexpr std::uint8_t kCsGpio = 9U;
    static constexpr std::uint8_t kBusyGpio = 13U;
    static constexpr std::uint8_t kResetGpio = 17U;
    static constexpr std::uint8_t kDio1Gpio = 45U;
};

/// @brief Optional host-test GPIO hooks for `TDeckSx1262Spi2Bus`.
struct Sx1262GpioHooks
{
    void* context{nullptr};
    bool (*readBusy)(void* ctx) noexcept {nullptr};
    bool (*readDio1)(void* ctx) noexcept {nullptr};
    void (*setReset)(void* ctx, bool asserted) noexcept {nullptr};
    void (*delayUs)(void* ctx, std::uint32_t us) noexcept {nullptr};
};

/// @brief `ISx1262Bus` realization routing every SPI transfer through `Esp32S3Spi2BusArbiter`.
class TDeckSx1262Spi2Bus final : public hardware::realizations::ISx1262Bus
{
public:
    TDeckSx1262Spi2Bus(hardware::realizations::Esp32S3Spi2BusArbiter& arbiter,
                       std::uint8_t radioSlot) noexcept;

    void AttachGpioHooks(const Sx1262GpioHooks& hooks) noexcept { m_gpioHooks = hooks; }
    void SetRadioSlot(std::uint8_t radioSlot) noexcept { m_radioSlot = radioSlot; }
    /// @brief Configures ESP32-S3 IO_MUX & GPIO Matrix for BUSY=13, RST=17, and DIO1=45.
    void ConfigurePins() noexcept;

    [[nodiscard]] foundation::Status Transfer(std::span<const std::uint8_t> txData,
                                              std::span<std::uint8_t> rxData) noexcept override;
    [[nodiscard]] bool ReadBusy() const noexcept override;
    [[nodiscard]] bool ReadDio1() const noexcept override;
    void SetReset(bool asserted) noexcept override;
    void DelayUs(std::uint32_t microseconds) noexcept override;

    [[nodiscard]] std::uint64_t Transfers() const noexcept { return m_transfers; }
    [[nodiscard]] std::uint32_t ArbiterErrors() const noexcept { return m_arbiterErrors; }

private:
    hardware::realizations::Esp32S3Spi2BusArbiter& m_arbiter;
    std::uint8_t m_radioSlot{controllers_invalid_slot};
    Sx1262GpioHooks m_gpioHooks{};
    std::uint64_t m_transfers{0ULL};
    std::uint32_t m_arbiterErrors{0U};

    static constexpr std::uint8_t controllers_invalid_slot =
        hardware::controllers::SpiArbiterQueue::kInvalidSlot;
};

} // namespace gbx::system_image
