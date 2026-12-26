/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   BootPlatform.hpp
 *
 * Hardware-abstraction interfaces for the portable bootloader core: flash
 * storage, recovery display, boot input, USB/serial transport, security
 * eFuse snapshot, and system power/reboot actions. Implemented per target
 * MCU or host simulator; zero dynamic allocation.
 */
#pragma once

#include <string_view>

#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::bootloader
{

using foundation::Status;
using foundation::StatusCode;

inline constexpr u32 kDefaultFlashSectorBytes = 4096;
inline constexpr u16 kRecoveryDisplayWidth = 320;
inline constexpr u16 kRecoveryDisplayHeight = 240;

/// Raw sampled state of the boot-time directional trackball/nav inputs.
struct BootTrackballState
{
    bool up{false};
    bool down{false};
    bool left{false};
    bool right{false};
    bool click{false};
};

/// Logical key codes consumed by the Recovery menu state machine.
enum class BootInputKey : u8
{
    None = 0,
    Up = 1,
    Down = 2,
    Left = 3,
    Right = 4,
    Click = 5,
    Enter = 6,
    Back = 7,
};

/// Timestamped key press, release, or auto-repeat event.
struct BootInputEvent
{
    BootInputKey key{BootInputKey::None};
    bool pressed{false};
    bool repeated{false};
    u32 timestampMs{0};
};

/// Read-only snapshot of platform security fuse and key-provisioning state.
struct HardwareSecuritySnapshot
{
    bool secure_boot_v2_enabled{false};
    bool flash_encryption_xts_aes256{false};
    u32 efuse_anti_rollback_version{0};
    bool efuse_hmac_slot_present{false};
    bool owner_ed25519_key_set{false};
};

/// Status summary for an OTA update package detected on removable SD storage.
struct SdUpdateInfo
{
    bool sd_mounted{false};
    bool package_present{false};
    u32 package_size_bytes{0};
    bool sha256_match{false};
    bool signature_verified{false};
    char path[48]{};
    char reason[48]{};
};

/// Compact summary of the most recent kernel crash minidump.
struct CrashDumpSummary
{
    bool present{false};
    u8 slot{0xFF};
    u32 fault_pc{0};
    u32 exception_cause{0};
    u32 reset_reason{0};
    char process_name[24]{};
    char exception_name[24]{};
    char reset_name[24]{};
};

constexpr bool IsStorageAligned(u32 offset, usize len, u32 sectorBytes) noexcept
{
    if (sectorBytes == 0)
    {
        return false;
    }

    return (offset % sectorBytes) == 0 && (len % sectorBytes) == 0;
}

constexpr bool IsRangeInPartition(u32 totalBytes, u32 offset, usize len) noexcept
{
    if (offset > totalBytes)
    {
        return false;
    }

    return len <= static_cast<usize>(totalBytes - offset);
}

/// Sector-level flash storage abstraction implemented per board or host sim.
class IBootFlashStorage
{
public:
    virtual ~IBootFlashStorage() = default;

    virtual u32 TotalBytes() const noexcept = 0;
    virtual u32 SectorBytes() const noexcept = 0;
    [[nodiscard]] virtual Status Read(u32 offset, u8* dst, usize len) noexcept = 0;
    [[nodiscard]] virtual Status EraseSector(u32 offset) noexcept = 0;
    [[nodiscard]] virtual Status Write(u32 offset, const u8* src, usize len) noexcept = 0;
};

/// RGB565 recovery framebuffer output and backlight control interface.
class IBootDisplay
{
public:
    virtual ~IBootDisplay() = default;

    virtual u16 Width() const noexcept = 0;
    virtual u16 Height() const noexcept = 0;
    virtual void BlitRgb565(const u16* pixels) noexcept = 0;
    virtual void SetBacklight(bool enabled) noexcept = 0;
};

/// Polled input interface for Recovery navigation and boot-chord detection.
class IBootInput
{
public:
    virtual ~IBootInput() = default;

    virtual BootInputEvent Poll() noexcept = 0;
    virtual BootTrackballState ReadBootTrackball() noexcept = 0;
};

/// Bidirectional byte-stream transport backing the Fastboot protocol server.
class IBootTransport
{
public:
    virtual ~IBootTransport() = default;

    virtual usize AvailableBytes() noexcept = 0;
    virtual usize Read(u8* dst, usize maxLen) noexcept = 0;
    virtual usize Write(const u8* src, usize len) noexcept = 0;
    virtual bool IsConnected() noexcept = 0;
    virtual u32 LinkSpeedMbps() const noexcept = 0;
};

/// Read-only query interface for hardware secure boot and encryption state.
class ISecurityHardware
{
public:
    virtual ~ISecurityHardware() = default;

    virtual HardwareSecuritySnapshot ReadSnapshot() const noexcept = 0;
};

/// System lifecycle, RAM boot, logging, and telemetry callbacks for bootloader.
class IBootSystemActions
{
public:
    virtual ~IBootSystemActions() = default;

    virtual void Reboot() noexcept = 0;
    virtual void PowerOff() noexcept = 0;
    [[nodiscard]] virtual Status BootFromRam(const u8* image, usize size) noexcept = 0;
    virtual void LogLine(std::string_view line) noexcept = 0;
    virtual u32 MonotonicMs() const noexcept = 0;
    virtual usize AvailablePsramBytes() const noexcept = 0;
    virtual std::string_view DeviceSerial() const noexcept = 0;
};

} // namespace gbx::bootloader
