/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3UsbDwc2Engine.hpp
 *
 * Inline ESP32-S3 DWC2 USB-OTG (0x60080000) interrupt-status poll engine
 * handling USB reset, RX FIFO drain, EP0 control transfers (MSC + CDC-ACM),
 * Bulk OUT/IN streaming for EP1 (MSC) and EP2 (CDC), and ZLP termination.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero FreeRTOS, zero heap.
 *   - Zero OS or application domain concepts; strictly Layer 1 hardware logic.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Hardware/Realizations/Esp32S3UsbDwc2.hpp"
#include "gbx/Hardware/Realizations/UsbCdcSerial.hpp"

namespace gbx::hardware::realizations::usb_dwc2
{

/// @brief Runtime state for polled DWC2 EP0 control and bulk IN/OUT endpoints.
struct Dwc2PollState
{
    bool configured{false};
    bool ep0SetupPending{false};
    bool ep0PendingSetLineCoding{false};
    bool ep0TxZlp{false};
    bool mscInFlight{false};
    bool cdcInFlight{false};
    bool cdcOutPaused{false};
    std::uint8_t devAddress{0U};
    const std::uint8_t* ep0TxPtr{nullptr};
    std::size_t ep0TxRem{0U};
    std::array<std::uint8_t, 8U> ep0SetupBuf{};
    std::array<std::uint8_t, 8U> ep0DataOutBuf{};
    std::array<std::uint8_t, 100U> cfgDescBuf{};
    std::array<std::uint8_t, 64U> strDescBuf{};
};

#if defined(__XTENSA__)
inline void Ep0SendNext(Dwc2PollState& st) noexcept
{
    if (st.ep0TxRem > 0U && st.ep0TxPtr != nullptr)
    {
        const std::size_t n = (st.ep0TxRem > 64U) ? 64U : st.ep0TxRem;
        SendIn(0U, st.ep0TxPtr, n);
        st.ep0TxPtr += n;
        st.ep0TxRem -= n;
    }
    else if (st.ep0TxZlp)
    {
        st.ep0TxZlp = false;
        SendIn(0U, nullptr, 0U);
    }
}

inline void Ep0StartTx(Dwc2PollState& st, const std::uint8_t* p, std::size_t av,
                       std::uint16_t reqLen) noexcept
{
    const std::size_t n = (av < reqLen) ? av : reqLen;
    st.ep0TxPtr = p;
    st.ep0TxRem = n;
    st.ep0TxZlp = (n == 0U) || ((n < reqLen) && ((n % 64U) == 0U));
    Ep0SendNext(st);
}

template <typename ControllerT>
inline void HandleReset(Dwc2PollState& st, ControllerT& ctrl) noexcept
{
    st.configured = false;
    st.devAddress = 0U;
    st.mscInFlight = false;
    st.cdcInFlight = false;
    st.cdcOutPaused = false;
    st.ep0SetupPending = false;
    st.ep0PendingSetLineCoding = false;
    st.ep0TxPtr = nullptr;
    st.ep0TxRem = 0U;
    st.ep0TxZlp = false;
    ctrl.OnDwc2ResetEvent();
    ResetBulkEps();
}

template <typename ControllerT>
inline void HandleRxFifo(Dwc2PollState& st, ControllerT& ctrl) noexcept
{
    while ((Rd(kGintsts) & kIntRxflvl) != 0U)
    {
        const std::uint32_t s = Rd(kGrxstsp);
        const std::uint32_t ep = s & 15U;
        const std::uint32_t bc = (s >> 4U) & 0x7FFU;
        const std::uint32_t pk = (s >> 17U) & 15U;
        if (pk == 6U && bc == 8U)
        {
            RdFifo(st.ep0SetupBuf.data(), 8U);
            st.ep0SetupPending = true;
        }
        else if (pk == 2U && ep == 0U && st.ep0PendingSetLineCoding && bc == 7U)
        {
            RdFifo(st.ep0DataOutBuf.data(), 7U);
            (void)ctrl.CdcSerial().SetLineCoding({st.ep0DataOutBuf.data(), 7U});
            st.ep0PendingSetLineCoding = false;
            Ep0StartTx(st, nullptr, 0U, 0U);
        }
        else if (pk == 2U && (ep == 1U || ep == 2U) && bc > 0U && bc <= 64U)
        {
            std::array<std::uint8_t, 64U> pkt{};
            RdFifo(pkt.data(), bc);
            if (ep == 1U)
            {
                (void)ctrl.FeedMscBulkOut({pkt.data(), bc});
            }
            else
            {
                (void)ctrl.CdcSerial().PushHostRxBytes({pkt.data(), bc});
            }
        }
        else if (bc > 0U)
        {
            RdFifo(nullptr, bc);
        }
    }
}

template <typename ControllerT>
inline void HandleEp0Setup(Dwc2PollState& st, ControllerT& ctrl, bool hasMsc, bool hasCdc) noexcept
{
    st.ep0SetupPending = false;
    std::size_t rLen = 0U;
    bool stall = false;
    if (!ctrl.ProcessEp0Setup(st.ep0SetupBuf, st.cfgDescBuf, rLen, stall) || stall)
    {
        Set(DiepCtl(0U), kCtlStall);
        return;
    }
    if (st.ep0SetupBuf[1] == 0x05U)
    {
        Wr(kDcfg, (Rd(kDcfg) & ~kAddrMask) | (static_cast<std::uint32_t>(st.devAddress) << 4U));
        Ep0StartTx(st, nullptr, 0U, 0U);
    }
    else if (st.ep0SetupBuf[1] == 0x09U && st.configured)
    {
        std::uint32_t m = (1U << 0U) | (1U << 16U);
        if (hasMsc)
        {
            ConfigureBulkEp(1U);
            m |= (1U << 1U) | (1U << 17U);
        }
        if (hasCdc)
        {
            ConfigureBulkEp(2U);
            m |= (1U << 2U) | (1U << 18U);
        }
        Wr(kDaintmsk, m);
        Ep0StartTx(st, nullptr, 0U, 0U);
    }
    else if (!st.ep0PendingSetLineCoding)
    {
        const auto reqLen =
            static_cast<std::uint16_t>(st.ep0SetupBuf[6] | (st.ep0SetupBuf[7] << 8U));
        Ep0StartTx(st, st.cfgDescBuf.data(), rLen, reqLen);
    }
}

template <typename ControllerT>
inline void HandleOutEps(Dwc2PollState& st, ControllerT& ctrl, bool hasMsc, bool hasCdc) noexcept
{
    const std::uint32_t da = Rd(kDaint);
    if ((da & (1U << 16U)) != 0U)
    {
        const std::uint32_t i0 = Rd(DoepInt(0U));
        Wr(DoepInt(0U), i0);
        if ((i0 & kEpSetup) != 0U && st.ep0SetupPending)
        {
            HandleEp0Setup(st, ctrl, hasMsc, hasCdc);
        }
        ArmOut(0U);
    }
    if ((da & (1U << 17U)) != 0U)
    {
        const std::uint32_t i1 = Rd(DoepInt(1U));
        Wr(DoepInt(1U), i1);
        if ((i1 & kEpXferCompl) != 0U)
        {
            ArmOut(1U);
        }
    }
    if ((da & (1U << 18U)) != 0U)
    {
        const std::uint32_t i2 = Rd(DoepInt(2U));
        Wr(DoepInt(2U), i2);
        if ((i2 & kEpXferCompl) != 0U)
        {
            if ((UsbCdcSerial::kRingBytes - ctrl.CdcSerial().RxAvailable()) >= 64U)
            {
                ArmOut(2U);
            }
            else
            {
                st.cdcOutPaused = true;
            }
        }
    }
}

inline void HandleInEps(Dwc2PollState& st) noexcept
{
    const std::uint32_t da = Rd(kDaint);
    if ((da & (1U << 0U)) != 0U)
    {
        const std::uint32_t i0 = Rd(DiepInt(0U));
        Wr(DiepInt(0U), i0);
        if ((i0 & kEpXferCompl) != 0U)
        {
            Ep0SendNext(st);
        }
    }
    if ((da & (1U << 1U)) != 0U)
    {
        const std::uint32_t i1 = Rd(DiepInt(1U));
        Wr(DiepInt(1U), i1);
        if ((i1 & kEpXferCompl) != 0U)
        {
            st.mscInFlight = false;
        }
    }
    if ((da & (1U << 2U)) != 0U)
    {
        const std::uint32_t i2 = Rd(DiepInt(2U));
        Wr(DiepInt(2U), i2);
        if ((i2 & kEpXferCompl) != 0U)
        {
            st.cdcInFlight = false;
        }
    }
}

template <typename ControllerT>
inline void PollHardware(Dwc2PollState& st, ControllerT& ctrl, bool hasMsc, bool hasCdc) noexcept
{
    for (int i = 0; i < 32; ++i)
    {
        const std::uint32_t g = Rd(kGintsts) & kIntMask;
        if (g == 0U)
        {
            break;
        }
        if ((g & kIntRxflvl) != 0U)
        {
            HandleRxFifo(st, ctrl);
        }
        if ((g & kIntUsbrst) != 0U)
        {
            Wr(kGintsts, kIntUsbrst);
            HandleReset(st, ctrl);
        }
        if ((g & kIntEnumDone) != 0U)
        {
            Wr(kGintsts, kIntEnumDone);
            ArmOut(0U);
        }
        if ((g & kIntOep) != 0U)
        {
            HandleOutEps(st, ctrl, hasMsc, hasCdc);
        }
        if ((g & kIntIep) != 0U)
        {
            HandleInEps(st);
        }
    }
    if (!st.configured)
    {
        return;
    }
    std::array<std::uint8_t, 64U> pkt{};
    if (hasMsc && !st.mscInFlight)
    {
        if (const std::size_t n = ctrl.DrainMscBulkIn(pkt); n > 0U)
        {
            st.mscInFlight = true;
            SendIn(1U, pkt.data(), n);
        }
    }
    if (hasCdc)
    {
        if (st.cdcOutPaused && (UsbCdcSerial::kRingBytes - ctrl.CdcSerial().RxAvailable()) >= 64U)
        {
            st.cdcOutPaused = false;
            ArmOut(2U);
        }
        if (!st.cdcInFlight)
        {
            if (const std::size_t n = ctrl.CdcSerial().PopHostTxBytes(pkt); n > 0U)
            {
                st.cdcInFlight = true;
                SendIn(2U, pkt.data(), n);
            }
        }
    }
}
#endif

} // namespace gbx::hardware::realizations::usb_dwc2
