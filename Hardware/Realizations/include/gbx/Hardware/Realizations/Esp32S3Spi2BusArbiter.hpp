/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3Spi2BusArbiter.hpp
 *
 * Shared GP-SPI2 bus arbiter for display, microSD, and LoRa radio peripherals.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Hardware/Abstract/Buses.hpp"
#include "gbx/Hardware/Controllers/SpiArbiterQueue.hpp"

namespace gbx::hardware::realizations
{

// Pin and frequency defaults for ESP32-S3 GP-SPI2 shared bus on T-Deck hardware.
struct Esp32S3Spi2Pins
{
    static constexpr std::uint8_t kSckGpio = 40U;
    static constexpr std::uint8_t kMosiGpio = 41U;
    static constexpr std::uint8_t kMisoGpio = 38U;
    static constexpr std::uint8_t kDisplayCsGpio = 12U;
    static constexpr std::uint8_t kMicroSdCsGpio = 39U;
    static constexpr std::uint8_t kRadioCsGpio = 9U;

    static constexpr std::uint32_t kApbSourceClockHz = 80000000U;
    static constexpr std::uint32_t kDisplayDefaultHz = 40000000U;
    static constexpr std::uint32_t kDisplayMaxHz = 80000000U;
    static constexpr std::uint32_t kSdInitHz = 400000U;
    static constexpr std::uint32_t kSdTransferHz = 25000000U;
    static constexpr std::uint32_t kRadioDefaultHz = 8000000U;
};

struct Spi2ClockRegisterConfig
{
    std::uint32_t registerValue{0U};
    std::uint32_t actualClockHz{0U};
    std::uint16_t prescaler{0U};
    std::uint8_t dividerN{0U};
};

struct Spi2ClientConfig
{
    std::string_view name{};
    std::uint8_t chipSelectGpio{0xFFU};
    std::uint32_t clockHz{10000000U};
    std::uint8_t spiMode{0U};
    abstract::SpiBusClientPriority priority{abstract::SpiBusClientPriority::NormalDisplay};
    bool csActiveLow{true};
    bool allowDma{false};
    bool emitReleaseDummyByte{false};
};

struct Spi2BusLease
{
    std::uint32_t ticketId{0U};
    std::uint8_t clientSlot{controllers::SpiArbiterQueue::kInvalidSlot};
    std::uint8_t chipSelectGpio{0xFFU};
    std::uint32_t activeClockHz{0U};
    std::uint8_t activeSpiMode{0U};
};

struct Spi2DefaultDeviceSlots
{
    std::uint8_t displaySlot{controllers::SpiArbiterQueue::kInvalidSlot};
    std::uint8_t storageSlot{controllers::SpiArbiterQueue::kInvalidSlot};
    std::uint8_t radioSlot{controllers::SpiArbiterQueue::kInvalidSlot};
};

// Hardware transport abstraction separating SPI2 register programming from arbiter logic.
class ISpi2HardwarePort
{
public:
    virtual ~ISpi2HardwarePort() = default;

    [[nodiscard]] virtual foundation::Status
    InitializePins(std::uint8_t sckGpio, std::uint8_t mosiGpio, std::uint8_t misoGpio) noexcept = 0;
    [[nodiscard]] virtual foundation::Status ConfigureChipSelectPin(std::uint8_t csGpio,
                                                                    bool activeLow) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    SetChipSelectAsserted(std::uint8_t csGpio, bool asserted, bool activeLow) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    ConfigureClockMode(std::uint32_t clockHz, std::uint8_t spiMode, bool allowDma) noexcept = 0;
    [[nodiscard]] virtual foundation::Status TransferBytes(std::span<const std::uint8_t> txBytes,
                                                           std::span<std::uint8_t> rxBytes,
                                                           std::uint8_t txFillByte,
                                                           std::uint32_t timeoutUs) noexcept = 0;
    [[nodiscard]] virtual std::uint64_t CurrentTimeUs() const noexcept = 0;
    virtual void PauseSpin() noexcept {}
};

// Bare-metal ESP32-S3 GP-SPI2 MMIO hardware port (host-safe fallback outside Xtensa).
class Esp32S3Spi2MmioPort final : public ISpi2HardwarePort
{
public:
    static constexpr std::uint32_t kDefaultPollLimit = 200000U;

    explicit Esp32S3Spi2MmioPort(std::uint32_t pollLimit = kDefaultPollLimit) noexcept;

    [[nodiscard]] static constexpr Spi2ClockRegisterConfig
    ComputeClockRegister(std::uint32_t targetHz,
                         std::uint32_t sourceClockHz = Esp32S3Spi2Pins::kApbSourceClockHz) noexcept
    {
        if (targetHz == 0U || sourceClockHz == 0U)
        {
            return Spi2ClockRegisterConfig{};
        }
        if (targetHz >= sourceClockHz)
        {
            return Spi2ClockRegisterConfig{1U << 31U, sourceClockHz, 0U, 0U};
        }
        const std::uint32_t totalDiv = (sourceClockHz + targetHz - 1U) / targetHz;
        std::uint32_t pre = 1U;
        std::uint32_t cntN = totalDiv;
        if (totalDiv > 64U)
        {
            pre = (totalDiv + 63U) / 64U;
            if (pre > 16U)
            {
                pre = 16U;
            }
            cntN = (totalDiv + pre - 1U) / pre;
            if (cntN > 64U)
            {
                cntN = 64U;
            }
        }
        if (cntN < 2U)
        {
            cntN = 2U;
        }
        const std::uint32_t cntH = (cntN / 2U) - 1U;
        const std::uint32_t cntL = cntN - 1U;
        const std::uint32_t reg = ((pre - 1U) << 18U) | ((cntN - 1U) << 12U) | (cntH << 6U) | cntL;
        const std::uint32_t actualHz = sourceClockHz / (pre * cntN);
        return Spi2ClockRegisterConfig{reg, actualHz, static_cast<std::uint16_t>(pre - 1U),
                                       static_cast<std::uint8_t>(cntN - 1U)};
    }

    [[nodiscard]] foundation::Status InitializePins(std::uint8_t sckGpio, std::uint8_t mosiGpio,
                                                    std::uint8_t misoGpio) noexcept override;
    [[nodiscard]] foundation::Status ConfigureChipSelectPin(std::uint8_t csGpio,
                                                            bool activeLow) noexcept override;
    [[nodiscard]] foundation::Status SetChipSelectAsserted(std::uint8_t csGpio, bool asserted,
                                                           bool activeLow) noexcept override;
    [[nodiscard]] foundation::Status ConfigureClockMode(std::uint32_t clockHz, std::uint8_t spiMode,
                                                        bool allowDma) noexcept override;
    [[nodiscard]] foundation::Status TransferBytes(std::span<const std::uint8_t> txBytes,
                                                   std::span<std::uint8_t> rxBytes,
                                                   std::uint8_t txFillByte,
                                                   std::uint32_t timeoutUs) noexcept override;
    [[nodiscard]] std::uint64_t CurrentTimeUs() const noexcept override;

    [[nodiscard]] std::uint32_t LastClockRegister() const noexcept { return m_lastClockReg; }
    [[nodiscard]] std::uint32_t ActiveClockHz() const noexcept { return m_activeClockHz; }
    [[nodiscard]] std::uint8_t ActiveSpiMode() const noexcept { return m_activeSpiMode; }
    [[nodiscard]] std::uint32_t PollLimit() const noexcept { return m_pollLimit; }

private:
    std::uint32_t m_pollLimit{kDefaultPollLimit};
    std::uint32_t m_lastClockReg{0U};
    std::uint32_t m_activeClockHz{0U};
    std::uint8_t m_activeSpiMode{0U};
    bool m_initialized{false};
};

// Atomic priority-inheriting SPI2 bus arbiter coordinating Display, microSD, and LoRa.
class Esp32S3Spi2BusArbiter
{
public:
    static constexpr std::uint32_t kDefaultTransferTimeoutUs = 50000U;
    static constexpr std::uint32_t kDefaultAcquireTimeoutUs = 20000U;

    explicit Esp32S3Spi2BusArbiter(
        ISpi2HardwarePort& hardwarePort,
        std::uint32_t starvationLimit =
            controllers::SpiArbiterQueue::kDefaultStarvationLimit) noexcept;

    Esp32S3Spi2BusArbiter(const Esp32S3Spi2BusArbiter&) = delete;
    Esp32S3Spi2BusArbiter& operator=(const Esp32S3Spi2BusArbiter&) = delete;

    [[nodiscard]] foundation::Status
    InitializeBus(std::uint8_t sckGpio = Esp32S3Spi2Pins::kSckGpio,
                  std::uint8_t mosiGpio = Esp32S3Spi2Pins::kMosiGpio,
                  std::uint8_t misoGpio = Esp32S3Spi2Pins::kMisoGpio) noexcept;

    [[nodiscard]] foundation::Expected<std::uint8_t>
    RegisterClient(const Spi2ClientConfig& config) noexcept;
    [[nodiscard]] foundation::Expected<Spi2DefaultDeviceSlots> RegisterDefaultDevices() noexcept;

    [[nodiscard]] foundation::Status SetClientClockHz(std::uint8_t clientSlot,
                                                      std::uint32_t clockHz) noexcept;
    [[nodiscard]] foundation::Status SetClientMode(std::uint8_t clientSlot,
                                                   std::uint8_t spiMode) noexcept;

    [[nodiscard]] foundation::Expected<std::uint32_t>
    EnqueueRequest(std::uint8_t clientSlot) noexcept;
    [[nodiscard]] foundation::Expected<Spi2BusLease> GrantNextLease() noexcept;
    [[nodiscard]] foundation::Status CancelRequest(std::uint32_t ticketId) noexcept;

    [[nodiscard]] foundation::Expected<Spi2BusLease>
    AcquireBus(std::uint8_t clientSlot,
               std::uint32_t timeoutUs = kDefaultAcquireTimeoutUs) noexcept;
    [[nodiscard]] foundation::Status ReleaseBus(std::uint32_t ticketId) noexcept;

    [[nodiscard]] foundation::Status
    Transfer(std::uint32_t ticketId, std::span<const std::uint8_t> txBytes,
             std::span<std::uint8_t> rxBytes, std::uint8_t txFillByte = 0xFFU,
             std::uint32_t timeoutUs = kDefaultTransferTimeoutUs) noexcept;

    [[nodiscard]] foundation::Status PulseUnselectedDummyBytes(std::uint32_t ticketId,
                                                               std::size_t byteCount,
                                                               std::uint32_t clockHz) noexcept;

    [[nodiscard]] bool ShouldYield() const noexcept
    {
        const foundation::ScopedInterruptLock guard(m_lock);
        return m_queue.ShouldActiveYield();
    }
    [[nodiscard]] foundation::Status DeassertAllChipSelects() noexcept
    {
        const foundation::ScopedInterruptLock guard(m_lock);
        return DeassertAllChipSelectsLocked();
    }
    [[nodiscard]] controllers::SpiArbiterSnapshot Snapshot() const noexcept
    {
        const foundation::ScopedInterruptLock guard(m_lock);
        return m_queue.Snapshot();
    }
    [[nodiscard]] std::uint32_t ActiveBusClockHz() const noexcept { return m_activeClockHz; }
    [[nodiscard]] std::uint8_t ActiveBusSpiMode() const noexcept { return m_activeSpiMode; }
    [[nodiscard]] std::uint64_t TotalClockSwitches() const noexcept { return m_clockSwitchCount; }
    [[nodiscard]] std::uint64_t TotalModeSwitches() const noexcept { return m_modeSwitchCount; }

private:
    struct ClientRecord
    {
        Spi2ClientConfig config{};
        bool registered{false};
    };

    struct PendingMirror
    {
        controllers::SpiTransferTicket ticket{};
        bool occupied{false};
    };

    [[nodiscard]] bool IsNextGrantTicketLocked(std::uint32_t ticketId) const noexcept
    {
        const std::uint32_t lim = m_queue.StarvationLimit();
        std::size_t bestIdx = m_pendingMirror.size();
        for (std::size_t i = 0U; i < m_pendingMirror.size(); ++i)
        {
            if (!m_pendingMirror[i].occupied)
            {
                continue;
            }
            if (bestIdx >= m_pendingMirror.size())
            {
                bestIdx = i;
                continue;
            }
            const auto& c = m_pendingMirror[i].ticket;
            const auto& b = m_pendingMirror[bestIdx].ticket;
            const bool cs = c.skippedCount >= lim;
            const bool bs = b.skippedCount >= lim;
            const bool better = (cs != bs)
                                    ? cs
                                    : (cs ? (c.skippedCount > b.skippedCount ||
                                             (c.skippedCount == b.skippedCount &&
                                              c.enqueueSequence < b.enqueueSequence))
                                          : (static_cast<std::uint8_t>(c.effectivePriority) >
                                                 static_cast<std::uint8_t>(b.effectivePriority) ||
                                             (c.effectivePriority == b.effectivePriority &&
                                              c.enqueueSequence < b.enqueueSequence)));
            if (better)
            {
                bestIdx = i;
            }
        }
        return bestIdx < m_pendingMirror.size() &&
               m_pendingMirror[bestIdx].ticket.ticketId == ticketId;
    }

    void TrackPendingLocked(const controllers::SpiTransferTicket& ticket) noexcept
    {
        for (PendingMirror& e : m_pendingMirror)
        {
            if (!e.occupied)
            {
                e = PendingMirror{ticket, true};
                return;
            }
        }
    }

    void UntrackPendingLocked(std::uint32_t ticketId, bool recordSkip,
                              std::uint64_t grantedSeq = 0ULL) noexcept
    {
        for (PendingMirror& e : m_pendingMirror)
        {
            if (e.occupied && e.ticket.ticketId == ticketId)
            {
                e.occupied = false;
            }
            else if (recordSkip && e.occupied && e.ticket.enqueueSequence < grantedSeq)
            {
                ++e.ticket.skippedCount;
            }
        }
    }

    [[nodiscard]] foundation::Expected<Spi2BusLease>
    ActivateTicketLocked(const controllers::SpiTransferTicket& ticket) noexcept;
    [[nodiscard]] foundation::Status ApplyClientHardwareConfigLocked(std::uint8_t slot) noexcept;
    [[nodiscard]] foundation::Status DeassertAllChipSelectsLocked() noexcept;
    [[nodiscard]] bool IsActiveTicketLocked(std::uint32_t ticketId) const noexcept;

    ISpi2HardwarePort& m_port;
    mutable foundation::InterruptSafeSpinLock m_lock{};
    controllers::SpiArbiterQueue m_queue;
    std::array<ClientRecord, controllers::SpiArbiterQueue::kMaxClients> m_clients{};
    std::array<PendingMirror, controllers::SpiArbiterQueue::kMaxPendingRequests> m_pendingMirror{};
    std::size_t m_clientCount{0U};
    std::uint32_t m_activeTicketId{0U};
    std::uint8_t m_activeSlot{controllers::SpiArbiterQueue::kInvalidSlot};
    std::uint32_t m_activeClockHz{0U};
    std::uint8_t m_activeSpiMode{0xFFU};
    bool m_activeAllowDma{false};
    bool m_busInitialized{false};
    std::uint64_t m_clockSwitchCount{0ULL};
    std::uint64_t m_modeSwitchCount{0ULL};
};

} // namespace gbx::hardware::realizations
