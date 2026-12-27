/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3UsbModeController.hpp
 *
 * OS-runtime switchable USB-C controller supporting Charge-Only isolation,
 * DWC2 (0x60080000) register/FIFO polling, MSC BOT+SCSI (EP1), CDC-ACM
 * (data EP2, notify EP3), Composite mode, and Fastboot BCB handoff.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero FreeRTOS, zero heap.
 *   - Uses native USB D- (GPIO 19) / D+ (GPIO 20); never touches GPIO 26..37.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/UsbDeviceController.hpp"
#include "gbx/Hardware/Realizations/Esp32S3UsbDwc2Engine.hpp"
#include "gbx/Hardware/Realizations/UsbCdcSerial.hpp"
#include "gbx/Hardware/Realizations/UsbMassStorageBot.hpp"

namespace gbx::hardware::realizations
{

/// @brief Platform callback writing a one-shot Fastboot latch into persistent BCB storage.
using FastbootBcbLatchCallback = foundation::Status (*)(void* context,
                                                        std::uint32_t reasonCode) noexcept;

/// @brief ESP32-S3 runtime USB-C mode controller implementing `IUsbDeviceController`.
class Esp32S3UsbModeController final : public abstract::IUsbDeviceController
{
public:
    static constexpr std::uint8_t kUsbDmGpio = 19U;
    static constexpr std::uint8_t kUsbDpGpio = 20U;
    static constexpr std::uint16_t kVendorId = 0x303AU;
    static constexpr std::uint16_t kProductIdCdc = 0x4001U;
    static constexpr std::uint16_t kProductIdMsc = 0x4002U;
    static constexpr std::uint16_t kProductIdComposite = 0x4003U;

    Esp32S3UsbModeController() noexcept = default;

    [[nodiscard]] foundation::Status BindMscBounceBuffer(std::span<std::uint8_t> buf) noexcept
    {
        if (buf.size() < 512U)
        {
            return foundation::StatusCode::InvalidArgument;
        }
        m_mscBounce = buf.first(512U);
        return foundation::Status::ok();
    }
    void RegisterFastbootLatchCallback(FastbootBcbLatchCallback cb, void* ctx) noexcept
    {
        m_fastbootCb = cb;
        m_fastbootCtx = ctx;
    }

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "esp32s3.usb.mode";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status Shutdown() noexcept;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override
    {
        return m_powerState;
    }
    [[nodiscard]] abstract::HardwareHealthReport health_report() const noexcept override
    {
        abstract::HardwareHealthReport rep{};
        rep.operational = m_initialized;
        return rep;
    }
    [[nodiscard]] bool is_vbus_present() const noexcept override { return m_vbusPresent; }
    [[nodiscard]] abstract::UsbLinkState link_state() const noexcept override
    {
        return m_linkState;
    }
    [[nodiscard]] abstract::UsbDeviceMode active_mode() const noexcept override { return m_mode; }
    [[nodiscard]] foundation::Status configure_mode(
        abstract::UsbDeviceMode mode,
        const abstract::UsbMassStorageLunBinding* massStorageLun = nullptr) noexcept override;
    [[nodiscard]] foundation::Status poll_mass_storage_io() noexcept override;
    [[nodiscard]] foundation::Status PollCdcIo() noexcept;
    [[nodiscard]] bool was_mass_storage_ejected_by_host() const noexcept override
    {
        return m_msc.WasEjectedByHost();
    }
    [[nodiscard]] bool is_cdc_terminal_connected() const noexcept override
    {
        return m_cdc.IsDtrAsserted();
    }
    [[nodiscard]] std::uint32_t cdc_host_baud_rate() const noexcept override
    {
        return m_cdc.BaudRate();
    }
    [[nodiscard]] foundation::Expected<std::size_t>
    cdc_write(std::span<const std::uint8_t> data, foundation::Duration timeout) noexcept override;
    [[nodiscard]] foundation::Expected<std::size_t>
    cdc_read(std::span<std::uint8_t> outBuffer, foundation::Duration timeout) noexcept override;
    [[nodiscard]] foundation::Status cdc_flush(foundation::Duration timeout) noexcept override;
    [[nodiscard]] foundation::Status register_vbus_callback(abstract::UsbVbusChangeCallback cb,
                                                            void* ctx) noexcept override
    {
        m_vbusCb = cb;
        m_vbusCtx = ctx;
        return foundation::Status::ok();
    }
    [[nodiscard]] abstract::UsbControllerStatistics statistics() const noexcept override;

    void NotifyVbusState(bool vbusPresent) noexcept;
    [[nodiscard]] foundation::Status RequestFastbootHandoff(std::uint32_t reasonCode) noexcept;
    void BuildDeviceDescriptor(std::span<std::uint8_t, 18U> out) const noexcept
    {
        usb_dwc2::WriteDeviceDescriptor(m_mode, kVendorId, kProductIdCdc, kProductIdMsc,
                                        kProductIdComposite, out);
    }
    [[nodiscard]] std::size_t
    BuildConfigurationDescriptor(std::span<std::uint8_t> out) const noexcept
    {
        return usb_dwc2::WriteConfigurationDescriptor(m_mode, out);
    }
    [[nodiscard]] bool ProcessEp0Setup(std::span<const std::uint8_t, 8U> setup,
                                       std::span<std::uint8_t> respOut, std::size_t& respLen,
                                       bool& outStall) noexcept;
    [[nodiscard]] foundation::Status FeedMscBulkOut(std::span<const std::uint8_t> p) noexcept
    {
        if (!p.empty() && ModeHasMsc())
        {
            if (m_msc.Phase() == UsbMscPhase::CommandIdle && p.size() == UsbBotConstants::kCbwSize)
            {
                return m_msc.ProcessCbw(p);
            }
            if (m_msc.Phase() == UsbMscPhase::DataOutPending)
            {
                const auto wr = m_msc.WriteDataOut(p);
                return wr.has_value() ? foundation::Status::ok() : wr.error();
            }
        }
        return foundation::Status::ok();
    }
    [[nodiscard]] std::size_t DrainMscBulkIn(std::span<std::uint8_t, 64U> out) noexcept
    {
        if (m_msc.Phase() == UsbMscPhase::DataInPending)
        {
            const auto rd = m_msc.ReadDataIn(out);
            return rd.has_value() ? rd.value() : 0U;
        }
        std::array<std::uint8_t, UsbBotConstants::kCswSize> csw{};
        if (m_msc.Phase() == UsbMscPhase::StatusPending && m_msc.BuildCsw(csw).is_ok())
        {
            std::memcpy(out.data(), csw.data(), csw.size());
            return csw.size();
        }
        return 0U;
    }
    void OnDwc2ResetEvent() noexcept
    {
        m_vbusPresent = true;
        m_linkState = abstract::UsbLinkState::VbusPresentUnattached;
    }

    [[nodiscard]] UsbMassStorageBot& MassStorage() noexcept { return m_msc; }
    [[nodiscard]] const UsbMassStorageBot& MassStorage() const noexcept { return m_msc; }
    [[nodiscard]] UsbCdcSerial& CdcSerial() noexcept { return m_cdc; }
    [[nodiscard]] const UsbCdcSerial& CdcSerial() const noexcept { return m_cdc; }
    [[nodiscard]] bool IsFastbootHandoffPending() const noexcept { return m_fastbootPending; }
    [[nodiscard]] bool IsConfigured() const noexcept { return m_dwc2.configured; }
    [[nodiscard]] std::uint8_t DeviceAddress() const noexcept { return m_dwc2.devAddress; }

private:
    void ApplyHardwarePhyMode(abstract::UsbDeviceMode mode) noexcept;
    void PollDwc2Hardware() noexcept;
    [[nodiscard]] bool HandleEp0StdReq(std::uint8_t req, std::uint8_t bm, std::uint16_t wVal,
                                       std::span<std::uint8_t> out, std::size_t& av,
                                       bool& done) noexcept;
    [[nodiscard]] bool HandleEp0ClassReq(std::uint8_t req, std::uint16_t wVal,
                                         std::span<std::uint8_t> out, std::size_t& av,
                                         bool& done) noexcept;
    [[nodiscard]] bool ModeHasMsc() const noexcept
    {
        return m_mode == abstract::UsbDeviceMode::MassStorageBlockBridge ||
               m_mode == abstract::UsbDeviceMode::CompositeConsoleMassStorage;
    }
    [[nodiscard]] bool ModeHasCdc() const noexcept
    {
        return m_mode == abstract::UsbDeviceMode::CdcAcmSerial ||
               m_mode == abstract::UsbDeviceMode::CompositeConsoleMassStorage;
    }

    UsbMassStorageBot m_msc{};
    UsbCdcSerial m_cdc{};
    usb_dwc2::Dwc2PollState m_dwc2{};
    std::span<std::uint8_t> m_mscBounce{};
    abstract::IBlockStorageDevice* m_lunDevice{nullptr};
    bool m_lunReadOnly{false};
    abstract::HardwarePowerState m_powerState{abstract::HardwarePowerState::PoweredOff};
    abstract::UsbDeviceMode m_mode{abstract::UsbDeviceMode::Disabled};
    abstract::UsbLinkState m_linkState{abstract::UsbLinkState::DetachedNoVbus};
    abstract::UsbVbusChangeCallback m_vbusCb{nullptr};
    void* m_vbusCtx{nullptr};
    FastbootBcbLatchCallback m_fastbootCb{nullptr};
    void* m_fastbootCtx{nullptr};
    bool m_vbusPresent{false};
    bool m_initialized{false};
    bool m_fastbootPending{false};
    std::uint32_t m_modeSwitches{0U};
    abstract::UsbControllerStatistics m_stats{};
};

static_assert(Esp32S3UsbModeController::kUsbDmGpio < 26U &&
                  Esp32S3UsbModeController::kUsbDpGpio < 26U,
              "USB D-/D+ pins must not collide with Octal Flash/PSRAM GPIO 26..37");

} // namespace gbx::hardware::realizations
