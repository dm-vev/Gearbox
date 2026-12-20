#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

// ============================================================================
// 1. GPIO Pin Contract (Pulls, Drive Strength, Edge IRQ, RTC Sleep Hold)
// ============================================================================

enum class GpioDirection : std::uint8_t {
  DisabledHighZ = 0,
  Input = 1,
  OutputPushPull = 2,
  OutputOpenDrain = 3,
  InputOutputOpenDrain = 4,
};

enum class GpioPullMode : std::uint8_t {
  Floating = 0,
  PullUp = 1,
  PullDown = 2,
  PullBoth = 3,
};

enum class GpioDriveStrength : std::uint8_t {
  Weak5mA = 0,
  Medium10mA = 1,
  Strong20mA = 2,
  Maximum40mA = 3,
};

enum class GpioInterruptTrigger : std::uint8_t {
  Disabled = 0,
  RisingEdge = 1,
  FallingEdge = 2,
  BothEdges = 3,
  LowLevel = 4,
  HighLevel = 5,
};

struct GpioPinConfiguration {
  GpioDirection direction{GpioDirection::Input};
  GpioPullMode pull_mode{GpioPullMode::Floating};
  GpioDriveStrength drive_strength{GpioDriveStrength::Strong20mA};
  bool initial_output_high{false};
  bool enable_glitch_filter{false};
  bool hold_during_sleep{false};
};

using GpioInterruptCallback = void (*)(void* context, bool current_level_high) noexcept;

class IGpioPin {
 public:
  virtual ~IGpioPin() = default;

  [[nodiscard]] virtual std::uint8_t pin_number() const noexcept { return 0xFFU; }
  [[nodiscard]] virtual foundation::Status configure(
      const GpioPinConfiguration& config) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_direction(GpioDirection direction) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_pull_mode(GpioPullMode pull_mode) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_drive_strength(
      GpioDriveStrength strength) noexcept = 0;

  [[nodiscard]] virtual foundation::Status set_level(bool high) noexcept = 0;
  [[nodiscard]] virtual bool read_level() const noexcept = 0;

  [[nodiscard]] virtual foundation::Status attach_interrupt(
      GpioInterruptTrigger trigger, GpioInterruptCallback callback, void* context) noexcept = 0;
  [[nodiscard]] virtual foundation::Status detach_interrupt() noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_interrupt_enabled(bool enabled) noexcept = 0;

  // Freezes output pad state across ESP32-S3 Light/Deep Sleep (critical for BOARD_POWERON & CS!).
  [[nodiscard]] virtual foundation::Status set_sleep_hold(bool hold_enabled) noexcept = 0;
};

// ============================================================================
// 2. PWM & Calibrated ADC Channel Contracts
// ============================================================================

struct PwmChannelConfiguration {
  std::uint32_t frequency_hz{20'000U};
  std::uint8_t resolution_bits{10};
  bool invert_output{false};
  bool retain_in_light_sleep{false};
};

class IPwmChannel {
 public:
  virtual ~IPwmChannel() = default;

  [[nodiscard]] virtual foundation::Status configure(
      const PwmChannelConfiguration& config) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_frequency_hz(
      std::uint32_t frequency_hz) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_duty_permille(std::uint16_t permille) noexcept = 0;
  [[nodiscard]] virtual std::uint16_t duty_permille() const noexcept = 0;
};

enum class AdcAttenuation : std::uint8_t {
  Db0_Max950mV = 0,
  Db2p5_Max1250mV = 1,
  Db6_Max1750mV = 2,
  Db12_Max3100mV = 3,
};

struct AdcChannelConfiguration {
  AdcAttenuation attenuation{AdcAttenuation::Db12_Max3100mV};
  std::uint8_t resolution_bits{12};
  std::uint8_t hardware_oversample_count{8};
  bool apply_efuse_curve_calibration{true};
};

class IAdcChannel {
 public:
  virtual ~IAdcChannel() = default;

  [[nodiscard]] virtual foundation::Status configure(
      const AdcChannelConfiguration& config) noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::uint16_t> read_raw_counts() noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::uint32_t>
  read_calibrated_millivolts() noexcept = 0;
};

// ============================================================================
// 3. SPI Master Bus & Scoped Arbitrated SPI Device Channel Contracts
// ============================================================================

enum class SpiClockPolarity : std::uint8_t {
  IdleLow_Cpol0 = 0,
  IdleHigh_Cpol1 = 1,
};

enum class SpiClockPhase : std::uint8_t {
  SampleFirstEdge_Cpha0 = 0,
  SampleSecondEdge_Cpha1 = 1,
};

enum class SpiBitOrder : std::uint8_t {
  MsbFirst = 0,
  LsbFirst = 1,
};

enum class SpiBusClientPriority : std::uint8_t {
  BackgroundStorage = 0,
  NormalDisplay = 1,
  ElevatedInteractive = 2,
  RealtimeRadioIrq = 3,
};

struct SpiChannelConfiguration {
  std::uint32_t clock_hz{10'000'000U};
  SpiClockPolarity polarity{SpiClockPolarity::IdleLow_Cpol0};
  SpiClockPhase phase{SpiClockPhase::SampleFirstEdge_Cpha0};
  SpiBitOrder bit_order{SpiBitOrder::MsbFirst};
  std::uint16_t cs_setup_nanoseconds{50};
  std::uint16_t cs_hold_nanoseconds{50};
  SpiBusClientPriority priority{SpiBusClientPriority::NormalDisplay};
  bool cs_active_low{true};

  [[nodiscard]] constexpr std::uint8_t spi_mode_number() const noexcept {
    return static_cast<std::uint8_t>((static_cast<std::uint8_t>(polarity) << 1U) |
                                     static_cast<std::uint8_t>(phase));
  }
};

struct SpiBusTransaction {
  std::span<const std::uint8_t> tx_bytes{};
  std::span<std::uint8_t> rx_bytes{};
  std::uint32_t clock_hz{10'000'000U};
  std::uint8_t spi_mode{0};
  bool keep_chip_select_active{false};
  bool allow_dma{true};
  std::uint8_t tx_fill_byte{0xFFU};  // 0xFF required when clocking SD cards with empty tx_bytes
};

using SpiAsyncCompletionCallback = void (*)(void* context, foundation::Status status,
                                            std::size_t bytes_transferred) noexcept;

struct SpiBusStatistics {
  std::uint64_t total_transactions{0};
  std::uint64_t dma_transactions{0};
  std::uint64_t bytes_transmitted{0};
  std::uint64_t bytes_received{0};
  std::uint32_t bus_error_count{0};
};

// Underlying physical SPI controller (e.g. ESP32-S3 GP-SPI2 with GDMA).
// Wrapped by PrioritySpiBusArbiter to multiplex ST7789, microSD, and SX1262 safely.
class ISpiBus : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::BusController;
  }

  [[nodiscard]] virtual std::uint32_t max_clock_hz() const noexcept = 0;
  [[nodiscard]] virtual std::size_t max_dma_chunk_bytes() const noexcept = 0;

  [[nodiscard]] virtual foundation::Status execute_transaction(
      const SpiChannelConfiguration& channel_config, IGpioPin* chip_select_pin,
      const SpiBusTransaction& transaction) noexcept = 0;

  [[nodiscard]] virtual foundation::Status submit_async_transaction(
      const SpiChannelConfiguration& channel_config, IGpioPin* chip_select_pin,
      const SpiBusTransaction& transaction, SpiAsyncCompletionCallback callback,
      void* callback_context) noexcept = 0;

  [[nodiscard]] virtual foundation::Status wait_async_idle(
      foundation::Duration timeout) noexcept = 0;

  // Emits `byte_count * 8` SCK pulses with MOSI held high (0xFF) and ALL chip-selects deasserted
  // (mandatory for SD card >=74-clock power-up sequence).
  [[nodiscard]] virtual foundation::Status clock_unselected_dummy_bytes(
      std::size_t byte_count, std::uint32_t clock_hz) noexcept = 0;

  [[nodiscard]] virtual SpiBusStatistics bus_statistics() const noexcept = 0;
};

// Scoped per-device channel on a shared SPI bus (automatically arbitrated & chip-selected).
class ISpiDeviceChannel {
 public:
  virtual ~ISpiDeviceChannel() = default;

  [[nodiscard]] virtual foundation::Status configure_channel(
      const SpiChannelConfiguration& config) noexcept = 0;
  [[nodiscard]] virtual SpiChannelConfiguration channel_configuration() const noexcept = 0;

  [[nodiscard]] virtual foundation::Status lock_bus() noexcept = 0;
  [[nodiscard]] virtual foundation::Status lock_bus_with_timeout(
      foundation::Duration timeout) noexcept = 0;
  virtual void unlock_bus() noexcept = 0;

  // True when a higher-priority client (such as SX1262 DIO1 IRQ) is waiting on the shared SPI bus,
  // signaling multi-block SD or display transfers to yield between chunks.
  [[nodiscard]] virtual bool higher_priority_waiter_pending() const noexcept { return false; }

  [[nodiscard]] virtual foundation::Status transfer(
      const SpiBusTransaction& transaction) noexcept = 0;

  [[nodiscard]] virtual foundation::Status transfer_async(
      const SpiBusTransaction& transaction, SpiAsyncCompletionCallback callback,
      void* callback_context) noexcept = 0;

  [[nodiscard]] virtual foundation::Status wait_async_complete(
      foundation::Duration timeout) noexcept = 0;

  [[nodiscard]] virtual foundation::Status pulse_unselected_clocks(
      std::size_t byte_count, std::uint32_t clock_hz) noexcept = 0;
};

// ============================================================================
// 4. I2C Master Bus (9-Clock Hang Recovery + Probe) & I2C Device Channel
// ============================================================================

struct I2cBusDiagnostics {
  std::uint32_t configured_clock_hz{400'000U};
  std::uint64_t total_transactions{0};
  std::uint32_t nack_errors{0};
  std::uint32_t arbitration_lost_errors{0};
  std::uint32_t clock_stretch_timeouts{0};
  std::uint32_t bus_hang_recoveries{0};
  bool sda_line_high{true};
  bool scl_line_high{true};
};

class II2cBus : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::BusController;
  }

  [[nodiscard]] virtual foundation::Status set_clock_hz(std::uint32_t clock_hz) noexcept = 0;
  [[nodiscard]] virtual std::uint32_t clock_hz() const noexcept = 0;

  // Issues 9 SCL clock pulses + manual STOP condition to release a slave holding SDA low across
  // warm reset (vital for Goodix GT911, ES7210, and T-Deck ESP32-C3 keyboard bus health).
  [[nodiscard]] virtual foundation::Status recover_hung_bus_9clock() noexcept = 0;

  [[nodiscard]] virtual foundation::Status probe_device(
      std::uint8_t address_7bit,
      foundation::Duration timeout = foundation::Duration::from_milliseconds(10)) noexcept = 0;

  [[nodiscard]] virtual foundation::Expected<std::size_t> scan_present_addresses(
      std::span<std::uint8_t> out_addresses_7bit) noexcept = 0;

  [[nodiscard]] virtual foundation::Status write_read_7bit(
      std::uint8_t address_7bit, std::span<const std::uint8_t> write_bytes,
      std::span<std::uint8_t> read_bytes, foundation::Duration timeout) noexcept = 0;

  [[nodiscard]] virtual foundation::Status write_prefix_and_payload_7bit(
      std::uint8_t address_7bit, std::span<const std::uint8_t> prefix_bytes,
      std::span<const std::uint8_t> payload_bytes, foundation::Duration timeout) noexcept = 0;

  [[nodiscard]] virtual I2cBusDiagnostics diagnostics() const noexcept = 0;
};

class II2cDeviceChannel {
 public:
  virtual ~II2cDeviceChannel() = default;

  [[nodiscard]] virtual std::uint8_t device_address_7bit() const noexcept = 0;
  virtual void set_device_address_7bit(std::uint8_t address_7bit) noexcept = 0;

  [[nodiscard]] virtual foundation::Status probe() noexcept = 0;
  [[nodiscard]] virtual foundation::Status recover_bus() noexcept = 0;

  [[nodiscard]] virtual foundation::Status write_read(
      std::span<const std::uint8_t> write_bytes, std::span<std::uint8_t> read_bytes) noexcept = 0;

  [[nodiscard]] virtual foundation::Status write_register8(std::uint8_t reg,
                                                           std::uint8_t value) noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::uint8_t> read_register8(
      std::uint8_t reg) noexcept = 0;

  [[nodiscard]] virtual foundation::Status write_register16_be(
      std::uint16_t reg, std::span<const std::uint8_t> payload) noexcept = 0;
  [[nodiscard]] virtual foundation::Status read_register16_be(
      std::uint16_t reg, std::span<std::uint8_t> out_bytes) noexcept = 0;
};

// ============================================================================
// 5. I2S Full-Duplex DMA Ring Bus Contract
// ============================================================================

enum class I2sSlotLayout : std::uint8_t {
  MonoLeft = 0,
  MonoRight = 1,
  StereoInterleaved = 2,
  TdmQuad4Channel = 3,
};

enum class I2sSerialStandard : std::uint8_t {
  PhilipsI2s = 0,
  MsbJustified = 1,
  PcmShortFrameSync = 2,
  PcmLongFrameSync = 3,
};

struct I2sDmaRingConfiguration {
  std::uint32_t sample_rate_hz{22'050U};
  std::uint8_t bits_per_sample{16};
  I2sSlotLayout slot_layout{I2sSlotLayout::StereoInterleaved};
  I2sSerialStandard standard{I2sSerialStandard::PhilipsI2s};
  std::uint16_t mclk_multiplier{256};
  std::uint8_t dma_descriptor_count{6};
  std::uint16_t frames_per_descriptor{256};
  bool enable_tx_channel{true};
  bool enable_rx_channel{false};
  bool zero_fill_on_tx_underrun{true};
};

struct I2sDmaRingStatistics {
  std::uint64_t tx_frames_committed{0};
  std::uint64_t rx_frames_captured{0};
  std::uint32_t tx_underrun_events{0};
  std::uint32_t rx_overrun_events{0};
  std::uint32_t tx_queued_frames{0};
  std::uint32_t rx_ready_frames{0};
};

class II2sBus : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::BusController;
  }

  [[nodiscard]] virtual foundation::Status configure_dma_ring(
      const I2sDmaRingConfiguration& config) noexcept = 0;
  [[nodiscard]] virtual foundation::Status start_dma(bool start_tx, bool start_rx) noexcept = 0;
  [[nodiscard]] virtual foundation::Status stop_dma(bool stop_tx, bool stop_rx) noexcept = 0;
  [[nodiscard]] virtual foundation::Status zero_tx_dma_ring() noexcept = 0;

  [[nodiscard]] virtual foundation::Expected<std::size_t> write_dma_bytes(
      std::span<const std::uint8_t> pcm_bytes, foundation::Duration timeout) noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::size_t> read_dma_bytes(
      std::span<std::uint8_t> out_pcm_bytes, foundation::Duration timeout) noexcept = 0;

  [[nodiscard]] virtual I2sDmaRingStatistics dma_statistics() const noexcept = 0;
  virtual void reset_xrun_counters() noexcept = 0;
};

// ============================================================================
// 6. UART Channel Contract (Framing, Flow Control, Break, RX-FIFO Timeout)
// ============================================================================

enum class UartParityMode : std::uint8_t {
  None = 0,
  Even = 1,
  Odd = 2,
};

enum class UartStopBits : std::uint8_t {
  One = 0,
  OnePointFive = 1,
  Two = 2,
};

enum class UartFlowControl : std::uint8_t {
  None = 0,
  HardwareRtsCts = 1,
  SoftwareXonXoff = 2,
};

struct UartConfiguration {
  std::uint32_t baud_rate{115'200U};
  std::uint8_t data_bits{8};
  UartParityMode parity{UartParityMode::None};
  UartStopBits stop_bits{UartStopBits::One};
  UartFlowControl flow_control{UartFlowControl::None};
  std::uint8_t rx_fifo_interrupt_threshold_bytes{96};
  std::uint8_t rx_idle_timeout_symbol_periods{10};
  bool invert_tx_line{false};
  bool invert_rx_line{false};
};

struct UartChannelStatus {
  std::size_t rx_buffered_bytes{0};
  std::size_t tx_free_bytes{0};
  std::uint32_t framing_error_count{0};
  std::uint32_t parity_error_count{0};
  std::uint32_t rx_fifo_overflow_count{0};
  std::uint32_t break_condition_count{0};
  bool clear_to_send_asserted{true};
};

class IUartChannel {
 public:
  virtual ~IUartChannel() = default;

  [[nodiscard]] virtual foundation::Status configure(const UartConfiguration& config) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_baud_rate(std::uint32_t baud_rate) noexcept = 0;
  [[nodiscard]] virtual std::uint32_t baud_rate() const noexcept = 0;

  [[nodiscard]] virtual foundation::Expected<std::size_t> write(
      std::span<const std::uint8_t> data) noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::size_t> read(
      std::span<std::uint8_t> buffer) noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<std::size_t> read_with_timeout(
      std::span<std::uint8_t> buffer, foundation::Duration timeout) noexcept = 0;

  [[nodiscard]] virtual foundation::Status flush_tx(foundation::Duration timeout) noexcept = 0;
  [[nodiscard]] virtual foundation::Status discard_rx_fifo() noexcept = 0;
  [[nodiscard]] virtual foundation::Status send_break_signal(
      std::uint16_t break_symbol_bits) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_modem_control(bool request_to_send,
                                                             bool data_terminal_ready) noexcept = 0;
  [[nodiscard]] virtual UartChannelStatus channel_status() const noexcept = 0;
};

// ============================================================================
// 7. Display Command & Pixel Transport Bus Contract
// ============================================================================

using DisplayBusAsyncCallback = void (*)(void* context, foundation::Status status) noexcept;

// Transport abstraction between a DisplayController (e.g. ST7789, ILI9341) and its physical bus
// (4-wire SPI+DC with async GDMA, 8-bit 8080 parallel, or MIPI DSI).
class IDisplayCommandBus {
 public:
  virtual ~IDisplayCommandBus() = default;

  [[nodiscard]] virtual foundation::Status hardware_reset() noexcept = 0;
  [[nodiscard]] virtual foundation::Status write_command(
      std::uint8_t command, std::span<const std::uint8_t> parameters = {}) noexcept = 0;
  [[nodiscard]] virtual foundation::Status read_command_parameters(
      std::uint8_t command, std::span<std::uint8_t> out_parameters,
      std::uint8_t dummy_clock_cycles = 0) noexcept = 0;
  [[nodiscard]] virtual foundation::Status write_pixels(
      std::span<const std::uint8_t> pixel_bytes) noexcept = 0;
  [[nodiscard]] virtual foundation::Status write_pixels_async(
      std::span<const std::uint8_t> pixel_bytes, DisplayBusAsyncCallback callback,
      void* callback_context) noexcept = 0;
  [[nodiscard]] virtual foundation::Status wait_pixels_complete(
      foundation::Duration timeout) noexcept = 0;
};

}  // namespace gbx::hardware::abstract
