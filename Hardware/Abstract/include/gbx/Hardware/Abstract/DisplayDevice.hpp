#pragma once

#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

enum class DisplayPixelFormat : std::uint8_t {
  Rgb565LittleEndian = 0,
  Rgb565BigEndianSpi = 1,
  Monochrome1Bit = 2,
  Rgb888Packed = 3,
};

enum class DisplayPixelByteOrder : std::uint8_t {
  LittleEndianCpuNative = 0,
  BigEndianMostSignificantByteFirst = 1,
};

enum class DisplayOrientation : std::uint8_t {
  Landscape0 = 0,
  Portrait90 = 1,
  Landscape180 = 2,
  Portrait270 = 3,
};

enum class DisplayTearingEffectMode : std::uint8_t {
  Disabled = 0,
  VerticalBlankingOnly = 1,
  BothBlankingIntervals = 2,
};

enum class DisplayGammaPreset : std::uint8_t {
  StandardSrgb2p2 = 0,
  OutdoorHighContrast = 1,
  NightWarmLowGlare = 2,
  Linear1p0 = 3,
};

struct DisplayRectangle {
  std::uint16_t x{0};
  std::uint16_t y{0};
  std::uint16_t width{0};
  std::uint16_t height{0};
};

struct DisplayCapabilities {
  std::uint16_t width_pixels{320};
  std::uint16_t height_pixels{240};
  DisplayPixelFormat native_pixel_format{DisplayPixelFormat::Rgb565BigEndianSpi};
  bool supports_partial_window_update{true};
  bool supports_variable_backlight{true};
  DisplayPixelByteOrder pixel_byte_order{
      DisplayPixelByteOrder::BigEndianMostSignificantByteFirst};
  bool supports_async_dma_present{true};
  bool supports_hardware_vertical_scroll{true};
  bool supports_tearing_effect_vsync{false};
  bool supports_gram_readback{false};
  std::uint16_t total_gram_scroll_lines{320};
  std::uint8_t nominal_refresh_hz{60};
};

struct DisplaySelfTestDiagnostics {
  std::uint8_t manufacturer_id{0};
  std::uint8_t driver_version_id{0};
  std::uint8_t driver_module_id{0};
  std::uint8_t power_mode_register{0};
  std::uint8_t madctl_register{0};
  std::uint8_t pixel_format_register{0};
  bool sleep_out_active{false};
  bool display_output_on{false};
  bool bus_communication_healthy{false};
};

using DisplayPresentAsyncCallback = void (*)(void* context, foundation::Status status) noexcept;

// Layer 1 (Abstract Hardware): Virtual Display API consumed by VirtualFileSystem /dev/display0.
// Supports dirty-rectangle DMA commits, async non-blocking DMA transfers, hardware GRAM vertical
// scrolling, VSync tearing-effect synchronization, gamma curves, blanking, and GRAM self-test.
class IDisplayDevice : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::Display;
  }

  [[nodiscard]] virtual DisplayCapabilities capabilities() const noexcept = 0;

  [[nodiscard]] virtual foundation::Status set_orientation(
      DisplayOrientation orientation) noexcept = 0;

  [[nodiscard]] virtual foundation::Status present_rectangle(
      DisplayRectangle region, std::span<const std::uint8_t> pixel_bytes) noexcept = 0;

  [[nodiscard]] virtual foundation::Status present_rectangle_async(
      DisplayRectangle region, std::span<const std::uint8_t> pixel_bytes,
      DisplayPresentAsyncCallback callback, void* callback_context) noexcept = 0;

  [[nodiscard]] virtual foundation::Status wait_present_complete(
      foundation::Duration timeout) noexcept = 0;

  // Hardware GRAM ring-scroll windowing (`top_fixed + scroll_lines + bottom_fixed` == GRAM lines).
  [[nodiscard]] virtual foundation::Status set_vertical_scroll_area(
      std::uint16_t top_fixed_lines, std::uint16_t scroll_area_lines,
      std::uint16_t bottom_fixed_lines) noexcept = 0;

  [[nodiscard]] virtual foundation::Status set_vertical_scroll_offset(
      std::uint16_t scroll_start_line) noexcept = 0;

  // Tearing-Effect (TE) VSync control.
  [[nodiscard]] virtual foundation::Status configure_tearing_effect(
      DisplayTearingEffectMode mode) noexcept = 0;
  [[nodiscard]] virtual foundation::Status wait_for_vsync(
      foundation::Duration timeout) noexcept = 0;

  // Optical tuning, blanking, and PWM backlight control.
  [[nodiscard]] virtual foundation::Status set_gamma_preset(
      DisplayGammaPreset preset) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_color_inversion(bool inverted) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_backlight_permille(
      std::uint16_t permille) noexcept = 0;
  [[nodiscard]] virtual std::uint16_t backlight_permille() const noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_blanked(bool blanked) noexcept = 0;

  // GRAM pixel readback (3 bytes RGB888 per pixel) and register self-test diagnostics.
  [[nodiscard]] virtual foundation::Status read_gram_rectangle(
      DisplayRectangle region, std::span<std::uint8_t> out_rgb888_bytes) noexcept = 0;
  [[nodiscard]] virtual foundation::Expected<DisplaySelfTestDiagnostics>
  run_self_test() noexcept = 0;
};

}  // namespace gbx::hardware::abstract
