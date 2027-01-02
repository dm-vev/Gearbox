/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3UsbModeController.cpp
 *
 * OS-runtime USB-C mode controller: Charge-Only isolation, DWC2 (0x60080000)
 * FIFO polling, MSC BOT+SCSI (EP1), CDC-ACM (EP2/3), and Fastboot handoff.
 */

#include "gbx/Hardware/Realizations/Esp32S3UsbModeController.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{

foundation::Status Esp32S3UsbModeController::initialize() noexcept
{
    m_mode = abstract::UsbDeviceMode::ChargingOnly;
    m_linkState = m_vbusPresent ? abstract::UsbLinkState::VbusPresentUnattached
                                : abstract::UsbLinkState::DetachedNoVbus;
    m_powerState = abstract::HardwarePowerState::Active;
    m_fastbootPending = false;
    m_dwc2.configured = false;
    ApplyHardwarePhyMode(m_mode);
    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status Esp32S3UsbModeController::Shutdown() noexcept
{
    m_msc.DetachLun();
    m_lunDevice = nullptr;
    m_cdc.Reset();
    m_mode = abstract::UsbDeviceMode::Disabled;
    m_dwc2.configured = false;
    ApplyHardwarePhyMode(m_mode);
    m_linkState = abstract::UsbLinkState::DetachedNoVbus;
    m_initialized = false;
    m_powerState = abstract::HardwarePowerState::PoweredOff;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3UsbModeController::set_power_state(abstract::HardwarePowerState targetState) noexcept
{
    if (!m_initialized && targetState == abstract::HardwarePowerState::Active)
    {
        return foundation::StatusCode::InvalidState;
    }
    m_powerState = targetState;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3UsbModeController::configure_mode(abstract::UsbDeviceMode mode,
                                         const abstract::UsbMassStorageLunBinding* lun) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    const bool msc = mode == abstract::UsbDeviceMode::MassStorageBlockBridge ||
                     mode == abstract::UsbDeviceMode::CompositeConsoleMassStorage;
    if (m_lunDevice && !m_msc.WasEjectedByHost() && m_lunDevice->is_media_present())
    {
        if (const auto st = m_lunDevice->flush(); !st.is_ok())
        {
            return st;
        }
    }
    if (msc)
    {
        if (lun == nullptr || lun->backing_storage == nullptr || m_mscBounce.size() < 512U)
        {
            return foundation::StatusCode::InvalidArgument;
        }
        if (lun->expected_media_generation != 0U &&
            lun->expected_media_generation != lun->backing_storage->media_generation())
        {
            return foundation::StatusCode::MediaRemoved;
        }
        const auto st = m_msc.AttachLun(lun->backing_storage, lun->read_only, m_mscBounce);
        if (!st.is_ok())
        {
            return st;
        }
        m_lunDevice = lun->backing_storage;
        m_lunReadOnly = lun->read_only;
    }
    else
    {
        m_msc.DetachLun();
        m_lunDevice = nullptr;
    }
    m_mode = mode;
    m_dwc2.configured = false;
    ++m_modeSwitches;
    ApplyHardwarePhyMode(mode);
    const bool idle =
        mode == abstract::UsbDeviceMode::ChargingOnly || mode == abstract::UsbDeviceMode::Disabled;
#if defined(__XTENSA__)
    if (!idle)
    {
        usb_dwc2::InitCore();
    }
#endif
    m_linkState = !m_vbusPresent ? abstract::UsbLinkState::DetachedNoVbus
                                 : (idle ? abstract::UsbLinkState::VbusPresentUnattached
                                         : abstract::UsbLinkState::ConfiguredActive);
    return foundation::Status::ok();
}

foundation::Status Esp32S3UsbModeController::poll_mass_storage_io() noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    PollDwc2Hardware();
    m_stats = statistics();
    return foundation::Status::ok();
}

foundation::Status Esp32S3UsbModeController::PollCdcIo() noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    PollDwc2Hardware();
    if (ModeHasCdc())
    {
        (void)m_cdc.PumpShellCommands();
    }
    m_stats = statistics();
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
Esp32S3UsbModeController::cdc_write(std::span<const std::uint8_t> data,
                                    foundation::Duration) noexcept
{
    if (!m_initialized || !ModeHasCdc())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    const auto r = m_cdc.Write(data);
    PollDwc2Hardware();
    m_stats = statistics();
    return r;
}

foundation::Expected<std::size_t> Esp32S3UsbModeController::cdc_read(std::span<std::uint8_t> out,
                                                                     foundation::Duration) noexcept
{
    if (!m_initialized || !ModeHasCdc())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    PollDwc2Hardware();
    const auto r = m_cdc.Read(out);
    m_stats = statistics();
    return r;
}

foundation::Status Esp32S3UsbModeController::cdc_flush(foundation::Duration) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    PollDwc2Hardware();
    return foundation::Status::ok();
}

abstract::UsbControllerStatistics Esp32S3UsbModeController::statistics() const noexcept
{
    abstract::UsbControllerStatistics out = m_stats;
    out.mass_storage_blocks_read = m_msc.BlocksRead();
    out.mass_storage_blocks_written = m_msc.BlocksWritten();
    out.cdc_rx_bytes = m_cdc.RxByteCount();
    out.cdc_tx_bytes = m_cdc.TxByteCount();
    out.endpoint_stall_or_protocol_errors = m_msc.ProtocolErrors();
    return out;
}

void Esp32S3UsbModeController::NotifyVbusState(bool present) noexcept
{
    const bool changed = (m_vbusPresent != present);
    m_vbusPresent = present;
    if (present)
    {
        m_stats.vbus_insertion_events += changed ? 1U : 0U;
        m_linkState = (m_mode == abstract::UsbDeviceMode::ChargingOnly ||
                       m_mode == abstract::UsbDeviceMode::Disabled)
                          ? abstract::UsbLinkState::VbusPresentUnattached
                          : abstract::UsbLinkState::ConfiguredActive;
    }
    else
    {
        m_dwc2.configured = false;
        m_linkState = abstract::UsbLinkState::DetachedNoVbus;
    }
    if (changed && m_vbusCb != nullptr)
    {
        m_vbusCb(m_vbusCtx, present);
    }
}

foundation::Status Esp32S3UsbModeController::RequestFastbootHandoff(std::uint32_t rc) noexcept
{
    if (!m_initialized || m_fastbootCb == nullptr)
    {
        return foundation::StatusCode::InvalidState;
    }
    const auto st = m_fastbootCb(m_fastbootCtx, rc);
    if (st.is_ok())
    {
        m_fastbootPending = true;
    }
    return st;
}

bool Esp32S3UsbModeController::HandleEp0StdReq(std::uint8_t req, std::uint8_t bm,
                                               std::uint16_t wVal, std::span<std::uint8_t> out,
                                               std::size_t& av, bool& done) noexcept
{
    if (req == 0x06U)
    {
        const auto t = static_cast<std::uint8_t>(wVal >> 8U);
        const auto idx = static_cast<std::uint8_t>(wVal);
        if (t == 1U && out.size() >= 18U)
        {
            BuildDeviceDescriptor(out.first<18U>());
            av = 18U;
        }
        else if (t == 2U)
        {
            av = BuildConfigurationDescriptor(out);
        }
        else if (t == 3U && idx == 0U && out.size() >= 4U)
        {
            std::memcpy(out.data(), usb_dwc2::kLangIdDesc, 4U);
            av = 4U;
        }
        else if (t == 3U && out.size() >= 64U)
        {
            av = usb_dwc2::BuildStringDescriptor(idx, m_dwc2.strDescBuf);
            std::memcpy(out.data(), m_dwc2.strDescBuf.data(), av);
        }
        return av != 0U;
    }
    if (req == 0x05U)
    {
        m_dwc2.devAddress = static_cast<std::uint8_t>(wVal & 0x7FU);
        done = true;
        return true;
    }
    if (req == 0x09U)
    {
        m_dwc2.configured = ((wVal & 0xFFU) != 0U);
        m_linkState = m_dwc2.configured ? abstract::UsbLinkState::ConfiguredActive
                                        : abstract::UsbLinkState::VbusPresentUnattached;
        done = true;
        return true;
    }
    if (req == 0x00U && out.size() >= 2U)
    {
        out[0] = 0U;
        out[1] = 0U;
        av = 2U;
        return true;
    }
    done = (req == 0x01U && (bm & 0x1FU) == 0x02U);
    return done;
}
bool Esp32S3UsbModeController::HandleEp0ClassReq(std::uint8_t req, std::uint16_t wVal,
                                                 std::span<std::uint8_t> out, std::size_t& av,
                                                 bool& done) noexcept
{
    if (req == 0xFEU && ModeHasMsc() && !out.empty())
    {
        out[0] = 0U;
        av = 1U;
        return true;
    }
    if (req == 0xFFU && ModeHasMsc())
    {
        m_msc.ResetTransport();
        done = true;
        return true;
    }
    if (req == 0x20U && ModeHasCdc())
    {
        m_dwc2.ep0PendingSetLineCoding = true;
        done = true;
        return true;
    }
    if (req == 0x21U && ModeHasCdc() && out.size() >= 7U)
    {
        m_cdc.EncodeLineCoding(out.first<7U>());
        av = 7U;
        return true;
    }
    if (req == 0x22U && ModeHasCdc())
    {
        m_cdc.SetControlLineState(wVal);
        done = true;
        return true;
    }
    return false;
}
bool Esp32S3UsbModeController::ProcessEp0Setup(std::span<const std::uint8_t, 8U> setup,
                                               std::span<std::uint8_t> out, std::size_t& rLen,
                                               bool& stall) noexcept
{
    const std::uint8_t bm = setup[0];
    const std::uint16_t wVal = static_cast<std::uint16_t>(setup[2] | (setup[3] << 8U));
    const std::uint16_t wLen = static_cast<std::uint16_t>(setup[6] | (setup[7] << 8U));
    rLen = 0U;
    stall = false;
    m_dwc2.ep0PendingSetLineCoding = false;
    std::size_t av = 0U;
    bool done = false;
    const bool ok = ((bm & 0x60U) == 0x00U) ? HandleEp0StdReq(setup[1], bm, wVal, out, av, done)
                                            : (((bm & 0x60U) == 0x20U) &&
                                               HandleEp0ClassReq(setup[1], wVal, out, av, done));
    if (!ok)
    {
        stall = true;
        return false;
    }
    rLen = done ? 0U : ((wLen < av) ? wLen : av);
    return true;
}
void Esp32S3UsbModeController::PollDwc2Hardware() noexcept
{
#if defined(__XTENSA__)
    if (m_mode != abstract::UsbDeviceMode::ChargingOnly &&
        m_mode != abstract::UsbDeviceMode::Disabled)
    {
        usb_dwc2::PollHardware(m_dwc2, *this, ModeHasMsc(), ModeHasCdc());
    }
#endif
}
} // namespace gbx::hardware::realizations
