#include "gbx/Bootloader/Esp32S3/TouchGt911.hpp"

#include <algorithm>
#include <array>

#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

constexpr std::array<u8, 2> kProbeAddresses{0x5Du, 0x14u};
constexpr std::array<u8, 2> kRegProductId{0x81u, 0x40u};
constexpr std::array<u8, 2> kRegStatus{0x81u, 0x4Eu};
constexpr std::array<u8, 2> kRegPoint0{0x81u, 0x50u};
constexpr std::array<u8, 3> kClearStatusCmd{0x81u, 0x4Eu, 0x00u};
constexpr u32 kReleaseGraceMs = 40u;

} // namespace

bool TouchGt911::Init(InputTDeck& i2c) noexcept
{
    HardwareBringup::Instance().ConfigureGpioInputPullup(regs::kPinTouchIrq);
    m_detected = false;
    m_addr7 = 0u;
    m_wasTouched = false;
    m_lastContactMs = 0u;
    m_lastX = 0;
    m_lastY = 0;

    for (const u8 addr : kProbeAddresses)
    {
        std::array<u8, 4> id{};
        if (i2c.I2cWriteRead(addr, kRegProductId.data(), kRegProductId.size(), id.data(),
                             id.size()) &&
            id[0] == '9' && id[1] == '1' && id[2] == '1')
        {
            m_addr7 = addr;
            m_detected = true;
            return true;
        }
    }
    return false;
}

bool TouchGt911::Poll(InputTDeck& i2c, u32 nowMs, TouchRawSample& out) noexcept
{
    if (!m_detected || i2c.IsI2cSuspended())
    {
        return false;
    }

    u8 status = 0u;
    if (!i2c.I2cWriteRead(m_addr7, kRegStatus.data(), kRegStatus.size(), &status, 1u))
    {
        return false;
    }

    if ((status & 0x80u) == 0u)
    {
        if (m_wasTouched && (nowMs - m_lastContactMs) >= kReleaseGraceMs)
        {
            m_wasTouched = false;
            out = TouchRawSample{false, m_lastX, m_lastY, nowMs};
            return true;
        }
        return false;
    }

    const u8 count = static_cast<u8>(status & 0x0Fu);
    std::array<u8, 4> rx{};
    bool readOk = false;
    if (count > 0u)
    {
        readOk =
            i2c.I2cWriteRead(m_addr7, kRegPoint0.data(), kRegPoint0.size(), rx.data(), rx.size());
    }

    static_cast<void>(i2c.I2cWriteBytes(m_addr7, kClearStatusCmd.data(), kClearStatusCmd.size()));

    if (count > 0u)
    {
        if (!readOk)
        {
            return false;
        }
        const i32 rawX = static_cast<i32>(rx[0]) | (static_cast<i32>(rx[1]) << 8);
        const i32 rawY = static_cast<i32>(rx[2]) | (static_cast<i32>(rx[3]) << 8);
        const i16 x = static_cast<i16>(std::clamp<i32>(rawY, 0, 319));
        const i16 y = static_cast<i16>(std::clamp<i32>(239 - rawX, 0, 239));
        m_wasTouched = true;
        m_lastContactMs = nowMs;
        m_lastX = x;
        m_lastY = y;
        out = TouchRawSample{true, x, y, nowMs};
        return true;
    }

    if (m_wasTouched)
    {
        m_wasTouched = false;
        out = TouchRawSample{false, m_lastX, m_lastY, nowMs};
        return true;
    }
    return false;
}

} // namespace gbx::bootloader::esp32s3
