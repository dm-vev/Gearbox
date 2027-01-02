/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   RecoveryAppInternal.hpp
 *
 * Internal coordinator declarations shared across RecoveryMain.cpp and
 * RecoveryAppActions.cpp: SystemActions adapter, RecoveryApp state machine,
 * and static framebuffer/Fastboot staging buffers. Zero heap allocation.
 */

#pragma once

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/BoardConfig.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/EfuseSecurity.hpp"
#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/SocBringup.hpp"
#include "gbx/Bootloader/Esp32S3/UsbFastbootDevice.hpp"
#include "gbx/Bootloader/FastbootProtocol.hpp"
#include "gbx/Bootloader/RecoveryMenuModel.hpp"
#include "gbx/Bootloader/RecoveryRenderer.hpp"

namespace gbx::bootloader::esp32s3
{

inline constexpr u32 kRtcHintFastboot = 0x47424642;     // "GBFB"
inline constexpr u32 kRtcHintFactoryReset = 0x47424652; // "GBFR"
inline constexpr usize kFastbootStagingBytes = 131072u;

extern u16 g_framebuffer[kFramebufferPixels];
extern u8 g_fastbootStaging[kFastbootStagingBytes];

class SystemActions final : public IBootSystemActions
{
public:
    SystemActions(HardwareBringup& hw, const EfuseSecurity& security) noexcept
        : m_hw(hw)
        , m_security(security)
    {
    }

    void Reboot() noexcept override { m_hw.Reboot(); }
    void PowerOff() noexcept override { m_hw.PowerOff(); }

    [[nodiscard]] Status BootFromRam(const u8* image, usize size) noexcept override
    {
        (void)image;
        (void)size;
        return StatusCode::NotSupported;
    }

    void LogLine(std::string_view line) noexcept override { m_hw.LogLine(line); }
    u32 MonotonicMs() const noexcept override { return m_hw.MonotonicMs(); }
    usize AvailablePsramBytes() const noexcept override
    {
        return static_cast<usize>(SocBringup::ProbeExternalPsramBytes());
    }
    std::string_view DeviceSerial() const noexcept override { return m_security.DeviceSerial(); }

private:
    HardwareBringup& m_hw;
    const EfuseSecurity& m_security;
};

class RecoveryApp
{
public:
    RecoveryApp() noexcept;

    [[noreturn]] void Run() noexcept;

private:
    void InitHardware() noexcept;
    void LoadMetadata() noexcept;
    bool EnterInitialScreen() noexcept;
    void StartFastbootUsb() noexcept;
    void EnterFastboot() noexcept;
    void PollFastboot() noexcept;

    void HandleAction(const RecoveryActionRequest& action) noexcept;
    void HandleLockdownAction(RecoveryActionKind kind) noexcept;
    void HandleSlotAction(const RecoveryActionRequest& action) noexcept;
    void ExecuteWipeXip() noexcept;
    void ExecuteFactoryReset() noexcept;
    [[nodiscard]] bool ExecuteSdUpdate() noexcept;
    void ExecuteRescueMassStorage() noexcept;
    void ErasePartition(BootPartitionId id, bool isLittleFs) noexcept;
    void RebootWithMode(BootRequestMode mode) noexcept;
    void RefreshScreen() noexcept;

    HardwareBringup& m_hw;
    FlashStorage m_flash;
    DisplaySt7789 m_display{};
    InputTDeck m_input{};
    EfuseSecurity m_security{};
    SystemActions m_actions;
    UsbFastbootDevice m_usb{};
    BootMetadataStore m_store;
    FastbootServer m_fastboot;
    RecoveryMenu m_menu{};
    RecoveryRenderer m_renderer;
    RecoveryRenderState m_renderState{};
    bool m_usbActive{false};
};

} // namespace gbx::bootloader::esp32s3
