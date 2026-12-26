/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3FlashBlockDevice.hpp
 *
 * Internal SPI1 NOR flash block storage device and host power-cut test port.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Abstract/BlockStorageDevice.hpp"

namespace gbx::hardware::realizations
{

// Low-level NOR flash transport hook (real ESP32-S3 ROM SPI flash or host simulator).
class INorFlashPort
{
public:
    virtual ~INorFlashPort() = default;

    [[nodiscard]] virtual std::uint32_t PartitionOffsetBytes() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t PartitionSizeBytes() const noexcept = 0;
    [[nodiscard]] virtual std::uint32_t EraseSectorBytes() const noexcept = 0;
    [[nodiscard]] virtual foundation::Status ReadBytes(std::uint32_t offsetBytes,
                                                       std::span<std::uint8_t> dst) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    ProgramBytes(std::uint32_t offsetBytes, std::span<const std::uint8_t> src) noexcept = 0;
    [[nodiscard]] virtual foundation::Status EraseSector(std::uint32_t sectorIndex) noexcept = 0;
    [[nodiscard]] virtual foundation::Status Flush() noexcept { return foundation::Status::ok(); }
};

// Host/test NOR flash port modeling real flash physics (erase=0xFF, program=bitwise AND)
// plus deterministic power-loss cut injection after N operations or N programmed bytes.
class MemoryNorFlashPort final : public INorFlashPort
{
public:
    static constexpr std::uint32_t kDefaultSectorBytes = 4096U;

    explicit MemoryNorFlashPort(std::span<std::uint8_t> backingBuffer,
                                std::uint32_t sectorBytes = kDefaultSectorBytes,
                                std::uint32_t baseOffsetBytes = 0x520000U) noexcept;

    void ResetErased() noexcept;
    void ArmPowerCutAfterOps(std::uint32_t remainingWriteEraseOps) noexcept;
    void ArmPowerCutAfterBytes(std::uint32_t remainingProgramBytes) noexcept;
    void ClearPowerCut() noexcept;
    [[nodiscard]] bool WasPowerCutTriggered() const noexcept { return m_powerCutTriggered; }
    [[nodiscard]] std::uint64_t TotalProgramOps() const noexcept { return m_programOps; }
    [[nodiscard]] std::uint64_t TotalEraseOps() const noexcept { return m_eraseOps; }

    [[nodiscard]] std::uint32_t PartitionOffsetBytes() const noexcept override
    {
        return m_baseOffsetBytes;
    }
    [[nodiscard]] std::uint32_t PartitionSizeBytes() const noexcept override
    {
        return static_cast<std::uint32_t>(m_buffer.size());
    }
    [[nodiscard]] std::uint32_t EraseSectorBytes() const noexcept override { return m_sectorBytes; }
    [[nodiscard]] foundation::Status ReadBytes(std::uint32_t offsetBytes,
                                               std::span<std::uint8_t> dst) noexcept override;
    [[nodiscard]] foundation::Status
    ProgramBytes(std::uint32_t offsetBytes, std::span<const std::uint8_t> src) noexcept override;
    [[nodiscard]] foundation::Status EraseSector(std::uint32_t sectorIndex) noexcept override;

private:
    std::span<std::uint8_t> m_buffer{};
    std::uint32_t m_sectorBytes{kDefaultSectorBytes};
    std::uint32_t m_baseOffsetBytes{0x520000U};
    std::uint32_t m_powerCutOpsRemaining{0U};
    std::uint32_t m_powerCutBytesRemaining{0U};
    bool m_powerCutOpsArmed{false};
    bool m_powerCutBytesArmed{false};
    bool m_powerCutTriggered{false};
    std::uint64_t m_programOps{0ULL};
    std::uint64_t m_eraseOps{0ULL};
};

// Optional dual-core peer parking callbacks invoked around SPI1 NOR flash
// reads, writes, and erases so Core 1 stays parked in IRAM while caches suspend.
struct FlashCoreParkHooks
{
    using ParkFn = foundation::Status (*)(void* context) noexcept;
    using ResumeFn = void (*)(void* context) noexcept;

    ParkFn parkPeerCore{nullptr};
    ResumeFn resumePeerCore{nullptr};
    void* context{nullptr};
};

// RAII scope invoking `FlashCoreParkHooks` around an individual NOR flash op.
class ScopedFlashPeerCorePark
{
public:
    explicit ScopedFlashPeerCorePark(const FlashCoreParkHooks& hooks) noexcept
        : m_hooks(hooks)
    {
        if (m_hooks.parkPeerCore != nullptr)
        {
            m_status = m_hooks.parkPeerCore(m_hooks.context);
            m_parked = m_status.is_ok();
        }
    }

    ~ScopedFlashPeerCorePark() noexcept
    {
        if (m_parked && m_hooks.resumePeerCore != nullptr)
        {
            m_hooks.resumePeerCore(m_hooks.context);
        }
    }

    ScopedFlashPeerCorePark(const ScopedFlashPeerCorePark&) = delete;
    ScopedFlashPeerCorePark& operator=(const ScopedFlashPeerCorePark&) = delete;

    [[nodiscard]] foundation::Status ParkStatus() const noexcept { return m_status; }

private:
    FlashCoreParkHooks m_hooks{};
    foundation::Status m_status{foundation::Status::ok()};
    bool m_parked{false};
};

// Layer 1 Internal SPI NOR Flash block storage device (default: LittleFS partition 0x520000, 2
// MiB).
class Esp32S3FlashBlockDevice final : public abstract::IBlockStorageDevice
{
public:
    static constexpr std::uint32_t kDefaultPartitionOffset = 0x520000U;
    static constexpr std::uint32_t kDefaultPartitionBytes = 2U * 1024U * 1024U;
    static constexpr std::uint32_t kDefaultSectorBytes = 4096U;

    explicit Esp32S3FlashBlockDevice(INorFlashPort* port = nullptr,
                                     const FlashCoreParkHooks& parkHooks = {}) noexcept;

    void SetCoreParkHooks(const FlashCoreParkHooks& hooks) noexcept { m_parkHooks = hooks; }
    [[nodiscard]] FlashCoreParkHooks CoreParkHooks() const noexcept { return m_parkHooks; }

    [[nodiscard]] std::string_view component_name() const noexcept override
    {
        return "ESP32-S3 Internal SPI NOR Flash";
    }
    [[nodiscard]] foundation::Status initialize() noexcept override;
    [[nodiscard]] foundation::Status
    set_power_state(abstract::HardwarePowerState targetState) noexcept override;
    [[nodiscard]] abstract::HardwarePowerState power_state() const noexcept override
    {
        return m_powerState;
    }

    [[nodiscard]] bool is_media_present() const noexcept override { return m_initialized; }
    [[nodiscard]] bool is_write_protected() const noexcept override { return m_geometry.read_only; }
    [[nodiscard]] std::uint32_t media_generation() const noexcept override { return m_generation; }
    [[nodiscard]] foundation::Expected<std::uint32_t> probe_media() noexcept override;
    [[nodiscard]] abstract::BlockStorageGeometry geometry() const noexcept override
    {
        return m_geometry;
    }
    [[nodiscard]] foundation::Status
    read_card_identification(abstract::BlockCardIdentification& outId) const noexcept override;

    [[nodiscard]] foundation::Status
    read_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                std::span<std::uint8_t> destination) noexcept override;
    [[nodiscard]] foundation::Status
    write_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                 std::span<const std::uint8_t> source) noexcept override;
    [[nodiscard]] foundation::Status erase_blocks(std::uint64_t firstBlock,
                                                  std::size_t blockCount) noexcept override;
    [[nodiscard]] foundation::Status flush() noexcept override;
    [[nodiscard]] abstract::BlockStorageStatistics statistics() const noexcept override
    {
        return m_stats;
    }

    [[nodiscard]] foundation::Status ReadRaw(std::uint32_t offsetBytes,
                                             std::span<std::uint8_t> dst) noexcept;
    [[nodiscard]] foundation::Status ProgramRaw(std::uint32_t offsetBytes,
                                                std::span<const std::uint8_t> src) noexcept;
    void SetReadOnly(bool readOnly) noexcept { m_geometry.read_only = readOnly; }

private:
    INorFlashPort* m_port{nullptr};
    FlashCoreParkHooks m_parkHooks{};
    abstract::BlockStorageGeometry m_geometry{kDefaultSectorBytes, 0ULL, false, false, 1U, 1U};
    abstract::BlockStorageStatistics m_stats{};
    abstract::HardwarePowerState m_powerState{abstract::HardwarePowerState::PoweredOff};
    std::uint32_t m_generation{0U};
    bool m_initialized{false};
};

} // namespace gbx::hardware::realizations
