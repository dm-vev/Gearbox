#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/HardwareComponent.hpp"

namespace gbx::hardware::abstract {

enum class GnssRestartMode : std::uint8_t {
  HotStartRetainAll = 0,
  WarmStartClearEphemeris = 1,
  ColdStartClearAllBbr = 2,
};

enum class GnssPowerSaveProfile : std::uint8_t {
  ContinuousFullPerformance = 0,
  BalancedCyclicTracking = 1,
  LowPowerInterval1Hz = 2,
  SoftwareBackupStandby = 3,
};

enum class GnssConstellationBit : std::uint32_t {
  None = 0U,
  Gps = 1U << 0,
  Glonass = 1U << 1,
  Galileo = 1U << 2,
  BeiDou = 1U << 3,
  Qzss = 1U << 4,
  SbasAugmentation = 1U << 5,
};
using GnssConstellationMask = foundation::Flags<GnssConstellationBit>;

enum class GnssProtocolBit : std::uint32_t {
  None = 0U,
  Nmea0183Ascii = 1U << 0,
  UbxBinary = 1U << 1,
};
using GnssProtocolMask = foundation::Flags<GnssProtocolBit>;

enum class GnssDynamicPlatformModel : std::uint8_t {
  Portable = 0,
  Stationary = 2,
  Pedestrian = 3,
  Automotive = 4,
  Airborne1g = 6,
};

struct GnssReceiverConfiguration {
  std::uint16_t navigation_rate_millihz{1'000U};  // 1000 mHz = 1 Hz, 5000 mHz = 5 Hz
  GnssProtocolMask active_protocols{
      GnssProtocolMask{GnssProtocolBit::Nmea0183Ascii} | GnssProtocolBit::UbxBinary};
  GnssConstellationMask constellations{
      GnssConstellationMask{GnssConstellationBit::Gps} | GnssConstellationBit::Glonass |
      GnssConstellationBit::Galileo | GnssConstellationBit::SbasAugmentation};
  GnssDynamicPlatformModel dynamic_model{GnssDynamicPlatformModel::Pedestrian};
  bool enable_1pps_timepulse{false};
};

struct GnssPpsPulseSnapshot {
  std::uint64_t pulse_sequence{0};
  std::uint64_t captured_monotonic_ns{0};
  std::int64_t associated_utc_unix_seconds{0};
  std::int32_t quantization_error_picoseconds{0};
  bool valid{false};
};

struct GnssRawFix {
  std::int32_t latitude_e7{0};
  std::int32_t longitude_e7{0};
  std::int32_t altitude_mm{0};
  std::uint32_t ground_speed_mm_per_s{0};
  std::uint16_t heading_decidegrees{0};
  std::uint16_t hdop_hundredths{9999};
  std::uint8_t satellites_used{0};
  bool fix_valid{false};
  std::int64_t utc_unix_seconds{0};
  std::uint32_t utc_nanoseconds{0};
  std::uint8_t satellites_in_view{0};
  std::uint8_t fix_dimension{0};  // 0 = no fix, 2 = 2D, 3 = 3D
  std::uint16_t vdop_hundredths{9999};
  std::uint32_t horizontal_accuracy_mm{0};
  std::uint64_t fix_monotonic_ns{0};
};

class IGnssReceiver : public IHardwareComponent {
 public:
  [[nodiscard]] HardwareClass hardware_class() const noexcept final {
    return HardwareClass::GnssReceiver;
  }

  [[nodiscard]] virtual foundation::Status configure_receiver(
      const GnssReceiverConfiguration& config) noexcept = 0;
  [[nodiscard]] virtual foundation::Status restart(GnssRestartMode restart_mode) noexcept = 0;
  [[nodiscard]] virtual foundation::Status set_power_save_profile(
      GnssPowerSaveProfile profile) noexcept = 0;
  [[nodiscard]] virtual GnssPowerSaveProfile power_save_profile() const noexcept = 0;

  // Drains incoming serial bytes through the NMEA/UBX frame state machine and returns bytes parsed.
  [[nodiscard]] virtual foundation::Expected<std::size_t> pump_serial_stream() noexcept = 0;
  [[nodiscard]] virtual foundation::Status poll_latest_fix(GnssRawFix& out_fix) noexcept = 0;
  [[nodiscard]] virtual foundation::Status latest_pps_pulse(
      GnssPpsPulseSnapshot& out_pps) const noexcept = 0;
};

}  // namespace gbx::hardware::abstract
