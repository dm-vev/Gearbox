/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer: System Image — T-Deck Plus
 * Module: gbx_tdeck_os
 * File: TDeckDisplayPump.hpp
 */
#pragma once
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/Registers.hpp"
#include <span>

namespace gbx::system_image::detail
{
namespace panel = bootloader::esp32s3;

inline bool SetDisplayTransferMode(bool txOnly) noexcept
{
#if defined(__XTENSA__)
    namespace r = panel::regs;
    r::WriteReg(r::kSpi2DmaConfReg, 0U);
    r::WriteReg(r::kSpi2UserReg,
                txOnly ? r::kSpiUserUsrMosi
                       : r::kSpiUserDoutDin | r::kSpiUserUsrMosi | r::kSpiUserUsrMiso);
    r::WriteReg(r::kSpi2CmdReg, r::kSpiCmdUpdate);
    for (unsigned i = 0; i < 10000U; ++i)
    {
        if (!(r::ReadReg(r::kSpi2CmdReg) & r::kSpiCmdUpdate))
        {
            return true;
        }
    }
    return false;
#else
    (void)txOnly;
    return true;
#endif
}

// Never enter the register path without ownership. The next poll retries a busy bus.
template <typename Bus, typename Operation>
bool WithDisplayLease(Bus& bus, std::uint8_t slot, Operation operation) noexcept
{
    const auto lease = bus.AcquireBus(slot, 0U);
    if (!lease.has_value())
    {
        return false;
    }
    const bool ok = SetDisplayTransferMode(true) && operation();
    const bool restored = SetDisplayTransferMode(false);
    return bus.ReleaseBus(lease->ticketId).is_ok() && restored && ok;
}

// Borrow the completed frame until all of its regions have reached the panel.
// A new Render must not overwrite the pixels or region list while Pending().
class DisplayPump
{
public:
    using Regions = std::span<const api::graphics::Rectangle>;
    explicit DisplayPump(Regions regions = {}) noexcept
        : m_regions(regions)
    {
    }
    [[nodiscard]] bool Pending() const noexcept { return !m_regions.empty(); }

    template <typename Bus, typename Driver>
    bool Present(Bus& bus, std::uint8_t slot, Driver& display, const bootloader::u16* pixels,
                 unsigned maxBands) noexcept
    {
        while (Pending() && maxBands)
        {
            const auto& r = m_regions.front();
            auto band = panel::DirtyRect::Clip(r.x, r.y, r.width, r.height,
                                               bootloader::kRecoveryDisplayWidth,
                                               bootloader::kRecoveryDisplayHeight);
            if (!band.valid)
            {
                m_regions = m_regions.subspan(1);
                continue;
            }
            const auto last = band.y1;
            band.y0 += m_sent;
            if (band.Height() > panel::DisplaySt7789::kDamageBandRows)
            {
                band.y1 = static_cast<bootloader::u16>(band.y0 +
                                                       panel::DisplaySt7789::kDamageBandRows - 1U);
            }
            // Release even when there was no pending request at the last yield check.
            if (!WithDisplayLease(bus, slot,
                                  [&]() noexcept { return display.BlitDamageBand(pixels, band); }))
            {
                return false;
            }
            --maxBands;
            m_sent += band.Height();
            if (band.y1 == last)
            {
                m_sent = 0;
                m_regions = m_regions.subspan(1);
            }
        }
        return !Pending();
    }

private:
    Regions m_regions;
    bootloader::u16 m_sent{};
};
} // namespace gbx::system_image::detail
