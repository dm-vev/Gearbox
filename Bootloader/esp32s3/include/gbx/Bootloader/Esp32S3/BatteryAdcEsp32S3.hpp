#pragma once

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

struct BatteryReading
{
    u16 voltageMv{3980U};
    u8 percent{78U};
    bool charging{false};
    bool lowWarning{false};
    bool criticalShutdown{false};
    bool valid{false};
};

class BatteryAdcEsp32S3
{
public:
    constexpr BatteryAdcEsp32S3() noexcept = default;

    static BatteryAdcEsp32S3& Instance() noexcept;

    void Init() noexcept;
    [[nodiscard]] BatteryReading Sample() noexcept;
    [[nodiscard]] static u8 VoltageMvToPercent(u16 mv) noexcept;
    [[nodiscard]] const BatteryReading& LastReading() const noexcept;
    void InjectHostSampleMv(u16 mv) noexcept;

private:
    [[nodiscard]] u16 ReadSingleRawSample() const noexcept;
    [[nodiscard]] u16 SampleInstantVoltageMv() noexcept;
    [[nodiscard]] bool UpdateChargingDetector(u16 instantMv, u16 filteredMv) noexcept;

    BatteryReading m_lastReading{};
    u16 m_emaMv{3980U};
    u16 m_prevInstantMv{3980U};
    u16 m_deltaAnchorMv{3980U};
    u16 m_hostSampleMv{3980U};
    u8 m_positiveDeltaStreak{0U};
    u8 m_criticalStreak{0U};
    bool m_initialized{false};
    bool m_hasEma{false};
};

} // namespace gbx::bootloader::esp32s3
