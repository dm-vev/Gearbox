/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostBootModeRunner.hpp
 *
 * In-window Recovery and Fastboot mode runner reusing the real `RecoveryMenu`,
 * `RecoveryRenderer`, `BootMetadataStore`, and `FastbootServer` against the
 * host 16 MiB composite flash (`HostBootFlash` + `HostNorFlashPort`).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/FastbootProtocol.hpp"
#include "gbx/Bootloader/RecoveryMenuModel.hpp"
#include "gbx/Bootloader/RecoveryRenderer.hpp"
#include "gbx/Simulator/HostStorageBackends.hpp"

namespace gbx::system_image
{
class TDeckStorageClock;
} // namespace gbx::system_image

namespace gbx::simulator
{

enum class HostBootMode : std::uint8_t
{
    NormalOs = 0U,
    Recovery = 1U,
    Fastboot = 2U,
};

enum class HostBootTransition : std::uint8_t
{
    None = 0U,
    RebootNormal = 1U,
    RebootRecovery = 2U,
    RebootFastboot = 3U,
    PowerOff = 4U,
};

/// @brief Composite 16 MiB flash mapping boot metadata and `flash.img` LittleFS.
class HostCompositeBootFlash final : public bootloader::IBootFlashStorage
{
public:
    HostCompositeBootFlash(HostBootFlash& bootFlash, HostNorFlashPort& norFlash) noexcept
        : m_bootFlash(bootFlash)
        , m_norFlash(norFlash)
    {
    }

    [[nodiscard]] bootloader::u32 TotalBytes() const noexcept override
    {
        return bootloader::kInternalFlashTotalBytes;
    }
    [[nodiscard]] bootloader::u32 SectorBytes() const noexcept override
    {
        return bootloader::kDefaultFlashSectorBytes;
    }
    [[nodiscard]] foundation::Status Read(bootloader::u32 off, bootloader::u8* dst,
                                          bootloader::usize len) noexcept override;
    [[nodiscard]] foundation::Status EraseSector(bootloader::u32 off) noexcept override;
    [[nodiscard]] foundation::Status Write(bootloader::u32 off, const bootloader::u8* src,
                                           bootloader::usize len) noexcept override;

private:
    HostBootFlash& m_bootFlash;
    HostNorFlashPort& m_norFlash;
};

/// @brief Host security hardware snapshot adapter for Recovery & Fastboot.
class HostBootSecurityHardware final : public bootloader::ISecurityHardware
{
public:
    void SetOwnerKeyPresent(bool present) noexcept { m_ownerKeyPresent = present; }
    [[nodiscard]] bootloader::HardwareSecuritySnapshot ReadSnapshot() const noexcept override;

private:
    bool m_ownerKeyPresent{false};
};

/// @brief Non-blocking localhost TCP Fastboot transport plus direct command injection.
class HostFastbootTcpTransport final : public bootloader::IBootTransport
{
public:
    static constexpr std::size_t kBufBytes = 256U;

    HostFastbootTcpTransport() noexcept = default;
    ~HostFastbootTcpTransport() override;
    HostFastbootTcpTransport(const HostFastbootTcpTransport&) = delete;
    HostFastbootTcpTransport& operator=(const HostFastbootTcpTransport&) = delete;

    void StartListen(std::uint16_t port) noexcept;
    void StopListen() noexcept;
    void PollNetwork() noexcept;
    void QueueInjectedRx(std::string_view cmd) noexcept;
    [[nodiscard]] std::size_t TakeTx(std::span<char> out) noexcept;

    [[nodiscard]] bootloader::usize AvailableBytes() noexcept override;
    [[nodiscard]] bootloader::usize Read(bootloader::u8* dst,
                                         bootloader::usize maxLen) noexcept override;
    [[nodiscard]] bootloader::usize Write(const bootloader::u8* src,
                                          bootloader::usize len) noexcept override;
    [[nodiscard]] bool IsConnected() noexcept override;
    [[nodiscard]] bootloader::u32 LinkSpeedMbps() const noexcept override { return 480U; }

private:
    int m_listenFd{-1};
    int m_clientFd{-1};
    std::array<std::uint8_t, kBufBytes> m_rxBuf{};
    std::size_t m_rxLen{0U};
    std::array<std::uint8_t, kBufBytes> m_txBuf{};
    std::size_t m_txLen{0U};
};

/// @brief System action sink capturing Recovery/Fastboot reboot and power-off requests.
class HostBootSystemActions final : public bootloader::IBootSystemActions
{
public:
    void Reset() noexcept { m_transition = HostBootTransition::None; }
    [[nodiscard]] HostBootTransition Transition() const noexcept { return m_transition; }
    void SetNowMs(std::uint32_t ms) noexcept { m_nowMs = ms; }

    void Reboot() noexcept override { m_transition = HostBootTransition::RebootNormal; }
    void PowerOff() noexcept override { m_transition = HostBootTransition::PowerOff; }
    [[nodiscard]] foundation::Status BootFromRam(const bootloader::u8*,
                                                 bootloader::usize) noexcept override
    {
        return foundation::StatusCode::NotSupported;
    }
    void LogLine(std::string_view line) noexcept override;
    [[nodiscard]] bootloader::u32 MonotonicMs() const noexcept override { return m_nowMs; }
    [[nodiscard]] bootloader::usize AvailablePsramBytes() const noexcept override
    {
        return 8U * 1024U * 1024U;
    }
    [[nodiscard]] std::string_view DeviceSerial() const noexcept override
    {
        return "GBX6-HOST-SIM";
    }

private:
    HostBootTransition m_transition{HostBootTransition::None};
    std::uint32_t m_nowMs{0U};
};

/// @brief Drives real `RecoveryMenu`, `RecoveryRenderer`, and `FastbootServer` on Host.
class HostBootModeRunner
{
public:
    static constexpr std::size_t kStagingBytes = 65536U;

    HostBootModeRunner(HostBootFlash& bootFlash, HostNorFlashPort& norFlash) noexcept;
    ~HostBootModeRunner() noexcept { Leave(); }
    HostBootModeRunner(const HostBootModeRunner&) = delete;
    HostBootModeRunner& operator=(const HostBootModeRunner&) = delete;

    void Enter(HostBootMode mode, std::span<std::uint16_t> framebuffer,
               std::uint16_t fastbootTcpPort, std::uint64_t nowMs,
               system_image::TDeckStorageClock* storageClock = nullptr) noexcept;
    void Leave() noexcept;
    void HandleInput(const bootloader::BootInputEvent& ev, std::uint64_t nowMs) noexcept;
    void Tick(std::uint64_t nowMs) noexcept;
    void Render() noexcept;

    [[nodiscard]] HostBootTransition ConsumeTransition() noexcept;
    [[nodiscard]] bool InjectFastbootCommand(std::string_view cmd, std::span<char> outResp,
                                             std::size_t& outLen) noexcept;
    [[nodiscard]] bool IsActive() const noexcept { return m_active; }
    [[nodiscard]] bootloader::RecoveryScreenId CurrentScreen() const noexcept
    {
        return m_menu.CurrentScreen();
    }

private:
    void LoadMetadata() noexcept;
    void SyncMenuContext() noexcept;
    void HandleAction(const bootloader::RecoveryActionRequest& action) noexcept;
    void HandleSlotAction(const bootloader::RecoveryActionRequest& action) noexcept;
    void HandleLockdownAction(bootloader::RecoveryActionKind kind) noexcept;
    void ProbeSdUpdate() noexcept;
    void ExecuteSdUpdate() noexcept;
    void ExecuteRescueMassStorage() noexcept;
    void ExecuteWipeXip() noexcept;
    void ExecuteFactoryReset() noexcept;

    HostNorFlashPort& m_norFlash;
    system_image::TDeckStorageClock* m_storageClock{nullptr};
    bool m_rescueMscActive{false};
    HostCompositeBootFlash m_flash;
    HostBootSecurityHardware m_security{};
    HostFastbootTcpTransport m_transport{};
    HostBootSystemActions m_actions{};
    bootloader::BootMetadataStore m_store;
    bootloader::RecoveryMenu m_menu{};
    bootloader::RecoveryRenderState m_state{};
    std::array<std::uint8_t, kStagingBytes> m_staging{};
    bootloader::FastbootServer m_fastboot;
    std::uint16_t* m_fbPixels{nullptr};
    std::uint16_t m_fastbootPort{5554U};
    HostBootTransition m_transition{HostBootTransition::None};
    bool m_active{false};
};

} // namespace gbx::simulator
