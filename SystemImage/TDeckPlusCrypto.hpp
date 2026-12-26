#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Security/CryptoBackendHook.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/Esp32S3/PeripheralPowerEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/PowerControlEsp32S3.hpp"
#include "gbx/Environment/PowerProfileService/PowerGovernor.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"

namespace gbx::system_image::detail
{

namespace esp = gbx::bootloader::esp32s3;
namespace pwr = gbx::environment::power_profile_service;
using gbx::apps::profiles::ProfileId;

inline bool HwSha256Block(void* ctx, std::uint32_t stateWords[8],
                          const std::uint8_t block[64]) noexcept
{
    static constexpr std::array<std::uint32_t, 8U> kIv{
        0x6A09E667U, 0xBB67AE85U, 0x3C6EF372U, 0xA54FF53AU,
        0x510E527FU, 0x9B05688CU, 0x1F83D9ABU, 0x5BE0CD19U,
    };
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        if (stateWords[i] != kIv[i])
        {
            return false;
        }
    }
    auto* accel = static_cast<gbx::hardware::realizations::Esp32S3CryptoAccel*>(ctx);
    gbx::hardware::realizations::Sha256BlockState st{};
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        st.words[i] = stateWords[i];
    }
    if (!accel->Sha256Block(st, std::span<const std::uint8_t, 64>{block, 64U}).is_ok())
    {
        return false;
    }
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        stateWords[i] = st.words[i];
    }
    return true;
}

inline bool HwAes256EncryptBlock(void* ctx, const std::uint8_t key[32], const std::uint8_t pt[16],
                                 std::uint8_t ct[16]) noexcept
{
    auto* accel = static_cast<gbx::hardware::realizations::Esp32S3CryptoAccel*>(ctx);
    return accel
        ->Aes256EncryptBlock(std::span<const std::uint8_t, 32>{key, 32U},
                             std::span<const std::uint8_t, 16>{pt, 16U},
                             std::span<std::uint8_t, 16>{ct, 16U})
        .is_ok();
}

inline bool HwTrngWord(void* ctx, std::uint32_t* outWord) noexcept
{
    auto* accel = static_cast<gbx::hardware::realizations::Esp32S3CryptoAccel*>(ctx);
    const auto res = accel->ReadTrngWord();
    if (!res.has_value() || outWord == nullptr)
    {
        return false;
    }
    *outWord = res.value();
    return true;
}

[[nodiscard]] inline pwr::PowerProfileKind MapProfile(ProfileId id) noexcept
{
    switch (id)
    {
    case ProfileId::Silent:
        return pwr::PowerProfileKind::Silent;
    case ProfileId::Outdoor:
        return pwr::PowerProfileKind::FieldMesh;
    case ProfileId::Eco:
        return pwr::PowerProfileKind::BatterySaver;
    case ProfileId::Airplane:
        return pwr::PowerProfileKind::Airplane;
    default:
        return pwr::PowerProfileKind::Normal;
    }
}

[[nodiscard]] inline esp::CpuFreqProfileMhz MapCpuFreq(std::uint16_t mhz) noexcept
{
    if (mhz <= 40U)
    {
        return esp::CpuFreqProfileMhz::Xtal40;
    }
    if (mhz <= 80U)
    {
        return esp::CpuFreqProfileMhz::Pll80;
    }
    return (mhz <= 160U) ? esp::CpuFreqProfileMhz::Pll160 : esp::CpuFreqProfileMhz::Pll240;
}

[[nodiscard]] inline esp::LoraHardwarePowerMode MapLoraMode(pwr::GovernorLoraMode mode) noexcept
{
    switch (mode)
    {
    case pwr::GovernorLoraMode::Off:
        return esp::LoraHardwarePowerMode::ColdSleep;
    case pwr::GovernorLoraMode::WarmSleep:
        return esp::LoraHardwarePowerMode::WarmSleep;
    case pwr::GovernorLoraMode::PowerSaveRx:
        return esp::LoraHardwarePowerMode::PowerSaveRx;
    case pwr::GovernorLoraMode::BoostedRx:
        return esp::LoraHardwarePowerMode::BoostedRx;
    default:
        return esp::LoraHardwarePowerMode::RxDutyCycle;
    }
}

} // namespace gbx::system_image::detail
