#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"

namespace gbx::hardware::controllers {

// Layer 2 (Bus Controller): Bridges an arbitrated ISpiDeviceChannel + Data/Command (D/CX) GPIO +
// optional hardware Reset GPIO into an abstract IDisplayCommandBus consumed by
// St7789DisplayController (supporting high-speed async DMA pixel bursts and slower register reads).
class Spi4WireDisplayBus final : public abstract::IDisplayCommandBus {
 public:
  Spi4WireDisplayBus(abstract::ISpiDeviceChannel& spi_channel,
                     abstract::IGpioPin& data_command_pin,
                     abstract::IGpioPin* reset_pin,
                     std::uint32_t pixel_write_clock_hz = 40'000'000U,
                     std::uint32_t register_read_clock_hz = 6'000'000U) noexcept
      : spi_channel_(spi_channel),
        data_command_pin_(data_command_pin),
        reset_pin_(reset_pin),
        pixel_clock_hz_(pixel_write_clock_hz),
        read_clock_hz_(register_read_clock_hz) {}

  [[nodiscard]] foundation::Status hardware_reset() noexcept override;
  [[nodiscard]] foundation::Status write_command(
      std::uint8_t command, std::span<const std::uint8_t> parameters = {}) noexcept override;
  [[nodiscard]] foundation::Status read_command_parameters(
      std::uint8_t command, std::span<std::uint8_t> out_parameters,
      std::uint8_t dummy_clock_cycles = 0) noexcept override;
  [[nodiscard]] foundation::Status write_pixels(
      std::span<const std::uint8_t> pixel_bytes) noexcept override;
  [[nodiscard]] foundation::Status write_pixels_async(
      std::span<const std::uint8_t> pixel_bytes, abstract::DisplayBusAsyncCallback callback,
      void* callback_context) noexcept override;
  [[nodiscard]] foundation::Status wait_pixels_complete(
      foundation::Duration timeout) noexcept override;

  [[nodiscard]] std::uint32_t pixel_clock_hz() const noexcept { return pixel_clock_hz_; }
  void set_pixel_clock_hz(std::uint32_t clock_hz) noexcept { pixel_clock_hz_ = clock_hz; }

 private:
  static void on_spi_dma_finished(void* raw_self, foundation::Status status,
                                  std::size_t bytes_transferred) noexcept;

  abstract::ISpiDeviceChannel& spi_channel_;
  abstract::IGpioPin& data_command_pin_;
  abstract::IGpioPin* reset_pin_{nullptr};
  std::uint32_t pixel_clock_hz_{40'000'000U};
  std::uint32_t read_clock_hz_{6'000'000U};
  abstract::DisplayBusAsyncCallback async_callback_{nullptr};
  void* async_callback_context_{nullptr};
  bool bus_locked_for_async_{false};
};

}  // namespace gbx::hardware::controllers
