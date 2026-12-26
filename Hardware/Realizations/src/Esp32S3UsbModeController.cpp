/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3UsbModeController.cpp
 *
 * OS-runtime switchable USB-C controller coordinating Charge-Only PHY isolation,
 * USB Mass Storage (BOT+SCSI), CDC-ACM virtual serial, and Fastboot BCB handoff.
 */

#include "gbx/Hardware/Realizations/Esp32S3UsbModeController.hpp"

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace
{

#if defined(GEARBOX_TARGET_ESP32S3)
constexpr std::uint32_t kUsbOtgDctlReg = 0x60080804U;
constexpr std::uint32_t kUsbOtgDctlSftDiscon = 1U << 1U;
constexpr std::uint32_t kUsbWrapOtgConfReg = 0x60008000U;
constexpr std::uint32_t kUsbWrapPadPullOverride = 1U << 12U;
constexpr std::uint32_t kUsbWrapPhySel = 1U << 19U;

inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}
[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}
#endif

} // namespace

foundation::Status
Esp32S3UsbModeController::BindMscBounceBuffer(std::span<std::uint8_t> bounceBuffer) noexcept
{
    if (bounceBuffer.size() < 512U)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_mscBounce = bounceBuffer.first(512U);
    return foundation::Status::ok();
}

void Esp32S3UsbModeController::RegisterFastbootLatchCallback(FastbootBcbLatchCallback cb,
                                                             void* context) noexcept
{
    m_fastbootCb = cb;
    m_fastbootCtx = context;
}

void Esp32S3UsbModeController::ApplyHardwarePhyMode(abstract::UsbDeviceMode mode) noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    if (mode == abstract::UsbDeviceMode::Disabled || mode == abstract::UsbDeviceMode::ChargingOnly)
    {
        MmioWrite(kUsbOtgDctlReg, MmioRead(kUsbOtgDctlReg) | kUsbOtgDctlSftDiscon);
        MmioWrite(kUsbWrapOtgConfReg, MmioRead(kUsbWrapOtgConfReg) | kUsbWrapPadPullOverride);
    }
    else
    {
        MmioWrite(kUsbWrapOtgConfReg,
                  (MmioRead(kUsbWrapOtgConfReg) | kUsbWrapPhySel) & ~kUsbWrapPadPullOverride);
        MmioWrite(kUsbOtgDctlReg, MmioRead(kUsbOtgDctlReg) & ~kUsbOtgDctlSftDiscon);
    }
#else
    (void)mode;
#endif
}

foundation::Status Esp32S3UsbModeController::initialize() noexcept
{
    m_mode = abstract::UsbDeviceMode::ChargingOnly;
    m_linkState = m_vbusPresent ? abstract::UsbLinkState::VbusPresentUnattached
                                : abstract::UsbLinkState::DetachedNoVbus;
    m_powerState = abstract::HardwarePowerState::Active;
    m_fastbootPending = false;
    ApplyHardwarePhyMode(m_mode);
    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status Esp32S3UsbModeController::Shutdown() noexcept
{
    m_msc.DetachLun();
    m_cdc.Reset();
    m_mode = abstract::UsbDeviceMode::Disabled;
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

abstract::HardwarePowerState Esp32S3UsbModeController::power_state() const noexcept
{
    return m_powerState;
}

abstract::HardwareHealthReport Esp32S3UsbModeController::health_report() const noexcept
{
    abstract::HardwareHealthReport rep{};
    rep.operational = m_initialized;
    return rep;
}

foundation::Status Esp32S3UsbModeController::configure_mode(
    abstract::UsbDeviceMode mode, const abstract::UsbMassStorageLunBinding* massStorageLun) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    const bool wantsMsc = mode == abstract::UsbDeviceMode::MassStorageBlockBridge ||
                          mode == abstract::UsbDeviceMode::CompositeConsoleMassStorage;
    if (wantsMsc)
    {
        if (massStorageLun == nullptr || massStorageLun->backing_storage == nullptr ||
            m_mscBounce.size() < 512U)
        {
            return foundation::StatusCode::InvalidArgument;
        }
        const foundation::Status st = m_msc.AttachLun(massStorageLun->backing_storage,
                                                      massStorageLun->read_only, m_mscBounce);
        if (!st.is_ok())
        {
            return st;
        }
    }
    else
    {
        m_msc.DetachLun();
    }

    m_mode = mode;
    m_modeSwitches += 1U;
    ApplyHardwarePhyMode(mode);
    if (mode == abstract::UsbDeviceMode::ChargingOnly || mode == abstract::UsbDeviceMode::Disabled)
    {
        m_linkState = m_vbusPresent ? abstract::UsbLinkState::VbusPresentUnattached
                                    : abstract::UsbLinkState::DetachedNoVbus;
    }
    else
    {
        m_linkState = m_vbusPresent ? abstract::UsbLinkState::ConfiguredActive
                                    : abstract::UsbLinkState::DetachedNoVbus;
    }
    return foundation::Status::ok();
}

foundation::Status Esp32S3UsbModeController::poll_mass_storage_io() noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (m_mode != abstract::UsbDeviceMode::MassStorageBlockBridge &&
        m_mode != abstract::UsbDeviceMode::CompositeConsoleMassStorage)
    {
        return foundation::Status::ok();
    }
    m_stats.mass_storage_blocks_read = m_msc.BlocksRead();
    m_stats.mass_storage_blocks_written = m_msc.BlocksWritten();
    m_stats.endpoint_stall_or_protocol_errors = m_msc.ProtocolErrors();
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
Esp32S3UsbModeController::cdc_write(std::span<const std::uint8_t> data,
                                    foundation::Duration) noexcept
{
    if (!m_initialized || (m_mode != abstract::UsbDeviceMode::CdcAcmSerial &&
                           m_mode != abstract::UsbDeviceMode::CompositeConsoleMassStorage))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    const auto res = m_cdc.Write(data);
    if (res.has_value())
    {
        m_stats.cdc_tx_bytes = m_cdc.TxByteCount();
    }
    return res;
}

foundation::Expected<std::size_t>
Esp32S3UsbModeController::cdc_read(std::span<std::uint8_t> outBuffer, foundation::Duration) noexcept
{
    if (!m_initialized || (m_mode != abstract::UsbDeviceMode::CdcAcmSerial &&
                           m_mode != abstract::UsbDeviceMode::CompositeConsoleMassStorage))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    const auto res = m_cdc.Read(outBuffer);
    if (res.has_value())
    {
        m_stats.cdc_rx_bytes = m_cdc.RxByteCount();
    }
    return res;
}

foundation::Status Esp32S3UsbModeController::cdc_flush(foundation::Duration) noexcept
{
    return m_initialized ? foundation::Status::ok() : foundation::StatusCode::InvalidState;
}

foundation::Status
Esp32S3UsbModeController::register_vbus_callback(abstract::UsbVbusChangeCallback callback,
                                                 void* callbackContext) noexcept
{
    m_vbusCb = callback;
    m_vbusCtx = callbackContext;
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

void Esp32S3UsbModeController::NotifyVbusState(bool vbusPresent) noexcept
{
    const bool changed = (m_vbusPresent != vbusPresent);
    m_vbusPresent = vbusPresent;
    if (vbusPresent)
    {
        if (changed)
        {
            m_stats.vbus_insertion_events += 1U;
        }
        m_linkState = (m_mode == abstract::UsbDeviceMode::ChargingOnly ||
                       m_mode == abstract::UsbDeviceMode::Disabled)
                          ? abstract::UsbLinkState::VbusPresentUnattached
                          : abstract::UsbLinkState::ConfiguredActive;
    }
    else
    {
        m_linkState = abstract::UsbLinkState::DetachedNoVbus;
    }
    if (changed && m_vbusCb != nullptr)
    {
        m_vbusCb(m_vbusCtx, vbusPresent);
    }
}

foundation::Status
Esp32S3UsbModeController::RequestFastbootHandoff(std::uint32_t reasonCode) noexcept
{
    if (!m_initialized || m_fastbootCb == nullptr)
    {
        return foundation::StatusCode::InvalidState;
    }
    const foundation::Status st = m_fastbootCb(m_fastbootCtx, reasonCode);
    if (st.is_ok())
    {
        m_fastbootPending = true;
    }
    return st;
}

void Esp32S3UsbModeController::BuildDeviceDescriptor(
    std::span<std::uint8_t, 18U> out) const noexcept
{
    for (std::uint8_t& b : out)
    {
        b = 0U;
    }
    out[0] = 18U;
    out[1] = 0x01U; // DEVICE descriptor
    out[2] = 0x00U;
    out[3] = 0x02U; // USB 2.0
    out[7] = 64U;   // EP0 max packet size
    foundation::write_little_endian_u16(out.data() + 8U, kVendorId);
    std::uint16_t pid = kProductIdCdc;
    if (m_mode == abstract::UsbDeviceMode::MassStorageBlockBridge)
    {
        pid = kProductIdMsc;
    }
    else if (m_mode == abstract::UsbDeviceMode::CompositeConsoleMassStorage)
    {
        pid = kProductIdComposite;
        out[4] = 0xEFU;
        out[5] = 0x02U;
        out[6] = 0x01U;
    }
    else if (m_mode == abstract::UsbDeviceMode::CdcAcmSerial)
    {
        out[4] = 0x02U;
    }
    foundation::write_little_endian_u16(out.data() + 10U, pid);
    out[12] = 0x00U;
    out[13] = 0x01U;
    out[14] = 1U;
    out[15] = 2U;
    out[16] = 3U;
    out[17] = 1U;
}

} // namespace gbx::hardware::realizations
