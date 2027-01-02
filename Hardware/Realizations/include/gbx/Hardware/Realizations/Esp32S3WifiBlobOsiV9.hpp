/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiBlobOsiV9.hpp
 *
 * Zero-FreeRTOS `wifi_osi_funcs_t` v9 runtime binding and lock-free SPSC
 * Ethernet II frame bridge feeding `BareMetalNetif`.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9Types.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiExtended.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiScan.hpp"

namespace gbx::hardware::realizations
{

// Lock-free single-producer/single-consumer Ethernet II frame ring (zero heap).
struct WifiBlobFrameSlot
{
    static constexpr std::size_t kMaxFrameBytes = 1536U;
    std::array<std::uint8_t, kMaxFrameBytes> bytes{};
    std::uint16_t length{0U};
};

template <std::size_t Capacity> class WifiBlobFrameRing
{
public:
    static_assert(Capacity >= 2U, "Ring capacity must be at least 2");

    [[nodiscard]] bool Push(std::span<const std::uint8_t> frame) noexcept
    {
        if (frame.empty() || frame.size() > WifiBlobFrameSlot::kMaxFrameBytes)
        {
            return false;
        }
        const std::size_t head = m_head.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1U) % Capacity;
        if (next == m_tail.load(std::memory_order_acquire))
        {
            ++m_dropped;
            return false;
        }
        WifiBlobFrameSlot& slot = m_slots[head];
        for (std::size_t i = 0U; i < frame.size(); ++i)
        {
            slot.bytes[i] = frame[i];
        }
        slot.length = static_cast<std::uint16_t>(frame.size());
        m_head.store(next, std::memory_order_release);
        return true;
    }

    [[nodiscard]] std::size_t Pop(std::span<std::uint8_t> outFrame) noexcept
    {
        const std::size_t tail = m_tail.load(std::memory_order_relaxed);
        if (tail == m_head.load(std::memory_order_acquire))
        {
            return 0U;
        }
        const WifiBlobFrameSlot& slot = m_slots[tail];
        if (outFrame.size() < slot.length)
        {
            return 0U;
        }
        for (std::size_t i = 0U; i < slot.length; ++i)
        {
            outFrame[i] = slot.bytes[i];
        }
        const std::size_t len = slot.length;
        m_tail.store((tail + 1U) % Capacity, std::memory_order_release);
        return len;
    }

    void Clear() noexcept
    {
        m_head.store(0U, std::memory_order_relaxed);
        m_tail.store(0U, std::memory_order_relaxed);
        m_dropped = 0U;
    }

    [[nodiscard]] std::uint32_t DroppedCount() const noexcept { return m_dropped; }

private:
    std::array<WifiBlobFrameSlot, Capacity> m_slots{};
    std::atomic<std::size_t> m_head{0U};
    std::atomic<std::size_t> m_tail{0U};
    std::uint32_t m_dropped{0U};
};

struct WifiBlobIrqCallbacks
{
    void* ctx{nullptr};
    void (*routeIntr)(void* ctx, std::int32_t cpuNo, std::uint32_t intrSource,
                      std::uint32_t intrNum, std::int32_t intrPrio) noexcept {nullptr};
    void (*clearIntr)(void* ctx, std::uint32_t intrSource,
                      std::uint32_t intrNum) noexcept {nullptr};
    void (*registerIsr)(std::int32_t intLine, void* handler, void* arg) noexcept {nullptr};
    void (*enableMask)(std::uint32_t mask) noexcept {nullptr};
    void (*disableMask)(std::uint32_t mask) noexcept {nullptr};
};

// Runtime binding for the 120-slot v9 shim (zero FreeRTOS, zero Kernel includes).
[[nodiscard]] bool WifiSleepLocked() noexcept;
class Esp32S3WifiBlobBridge;
void DrainWifiEvents(Esp32S3WifiBlobBridge& bridge) noexcept;
void BindWifiBlobOsiRuntime(Esp32S3WifiOsiExtended* extended,
                            const WifiBlobIrqCallbacks& irqCallbacks = {}) noexcept;

[[nodiscard]] EspWifiOsiFuncsV9* GetWifiOsiFuncsV9() noexcept;
[[nodiscard]] EspWifiInitConfig BuildDefaultWifiInitConfig() noexcept;
[[nodiscard]] Esp32S3WifiOsiExtended* GetBoundWifiBlobOsi() noexcept;

enum class WifiStaState : std::uint8_t
{
    Idle = 0U,
    Initializing = 1U,
    Connecting = 2U,
    Associated = 3U,
    Disconnected = 4U,
    Error = 5U,
};

struct WifiScanApRecord
{
    std::array<char, 33U> ssid{};
    std::uint8_t ssidLength{0U};
    std::int8_t rssiDbm{-100};
    std::uint8_t channel{0U};
    std::uint8_t authMode{0U};
};

// High-level radio blob lifecycle & Ethernet II SPSC netif bridge.
class Esp32S3WifiBlobBridge
{
public:
    static constexpr std::size_t kRxRingCapacity = 8U;
    static constexpr std::size_t kTxRingCapacity = 4U;
    static constexpr std::size_t kMaxSsidBytes = 32U;
    static constexpr std::size_t kMaxPassphraseBytes = 64U;

    using NetifRxSink = void (*)(void* ctx, std::span<const std::uint8_t> ethFrame) noexcept;

    Esp32S3WifiBlobBridge() noexcept = default;

    [[nodiscard]] foundation::Status Initialize(const EspWifiInitConfig& config) noexcept;
    [[nodiscard]] foundation::Status StartSta(std::string_view ssid,
                                              std::string_view passphrase) noexcept;
    [[nodiscard]] foundation::Status DisconnectSta() noexcept;
    [[nodiscard]] foundation::Status ScanNearbyNetworks(std::span<WifiScanApRecord> out,
                                                        std::size_t& outCount) noexcept;
    [[nodiscard]] foundation::Status TransmitFrame(std::span<const std::uint8_t> ethFrame) noexcept;
    [[nodiscard]] std::size_t PopRxFrame(std::span<std::uint8_t> outFrame) noexcept
    {
        return m_rxRing.Pop(outFrame);
    }
    std::size_t DrainRxToNetif(NetifRxSink sink, void* ctx) noexcept
    {
        if (sink == nullptr)
        {
            return 0U;
        }
        std::size_t drained = 0U;
        for (std::size_t len = m_rxRing.Pop(m_drainScratch); len > 0U;
             len = m_rxRing.Pop(m_drainScratch))
        {
            sink(ctx, std::span<const std::uint8_t>{m_drainScratch.data(), len});
            ++drained;
        }
        return drained;
    }
    [[nodiscard]] bool InjectRxFrameForTest(std::span<const std::uint8_t> ethFrame) noexcept
    {
        if (!m_rxRing.Push(ethFrame))
        {
            return false;
        }
        ++m_rxFrames;
        return true;
    }
    [[nodiscard]] std::size_t PopLoopbackTxForTest(std::span<std::uint8_t> outFrame) noexcept
    {
        return m_txRing.Pop(outFrame);
    }
    [[nodiscard]] bool IsInitialized() const noexcept { return m_initialized; }
    [[nodiscard]] bool IsStaConnected() const noexcept
    {
        return m_staState == WifiStaState::Associated;
    }
    [[nodiscard]] WifiStaState StaState() const noexcept { return m_staState; }
    [[nodiscard]] std::int8_t RssiDbm() const noexcept { return m_rssiDbm; }
    [[nodiscard]] const std::array<std::uint8_t, 6>& StaMac() const noexcept { return m_staMac; }
    void SetStaMac(const std::array<std::uint8_t, 6>& mac) noexcept { m_staMac = mac; }
    void RefreshRssi() noexcept;
    [[nodiscard]] Esp32S3WifiScan& Scan() noexcept { return m_scan; }
    static void ReportScanDone(bool success) noexcept;
    void MarkStaConnected(bool connected, std::int8_t rssiDbm = 0) noexcept
    {
        m_staState = connected ? WifiStaState::Associated : WifiStaState::Disconnected;
        m_rssiDbm = connected ? rssiDbm : static_cast<std::int8_t>(0);
    }
    [[nodiscard]] std::string_view ConfiguredSsid() const noexcept
    {
        return std::string_view{m_ssid.data(), m_ssidLen};
    }
    [[nodiscard]] std::string_view ConfiguredPassphrase() const noexcept
    {
        return std::string_view{m_passphrase.data(), m_passLen};
    }
    [[nodiscard]] std::uint32_t RxFrames() const noexcept { return m_rxFrames; }
    [[nodiscard]] std::uint32_t TxFrames() const noexcept { return m_txFrames; }

    static int OnDriverStaRx(void* buffer, std::uint16_t len, void* eb) noexcept;

private:
    [[nodiscard]] bool StoreStaCredentials(std::string_view ssid,
                                           std::string_view passphrase) noexcept
    {
        if (ssid.empty() || ssid.size() > kMaxSsidBytes ||
            passphrase.size() > kMaxPassphraseBytes ||
            (!passphrase.empty() && passphrase.size() < 8U))
        {
            return false;
        }
        m_ssid.fill('\0');
        m_passphrase.fill('\0');
        for (std::size_t i = 0U; i < ssid.size(); ++i)
        {
            m_ssid[i] = ssid[i];
        }
        for (std::size_t i = 0U; i < passphrase.size(); ++i)
        {
            m_passphrase[i] = passphrase[i];
        }
        m_ssidLen = static_cast<std::uint8_t>(ssid.size());
        m_passLen = static_cast<std::uint8_t>(passphrase.size());
        return true;
    }

    WifiBlobFrameRing<kRxRingCapacity> m_rxRing{};
    WifiBlobFrameRing<kTxRingCapacity> m_txRing{};
    std::array<std::uint8_t, WifiBlobFrameSlot::kMaxFrameBytes> m_drainScratch{};
    std::array<std::uint8_t, 6> m_staMac{0x02U, 0x47U, 0x42U, 0x58U, 0x06U, 0x01U};
    std::array<char, kMaxSsidBytes + 1U> m_ssid{};
    std::array<char, kMaxPassphraseBytes + 1U> m_passphrase{};
    std::uint8_t m_ssidLen{0U};
    std::uint8_t m_passLen{0U};
    std::int8_t m_rssiDbm{0};
    WifiStaState m_staState{WifiStaState::Idle};
    std::uint32_t m_rxFrames{0U};
    std::uint32_t m_txFrames{0U};
    Esp32S3WifiScan m_scan{};
    bool m_initialized{false};
};

// Implemented in Esp32S3WifiPhyInit.cpp (zero-heap ESP32-S3 PHY init data + critical sections).
[[nodiscard]] foundation::Status InitEsp32S3RadioPhy() noexcept;

} // namespace gbx::hardware::realizations
