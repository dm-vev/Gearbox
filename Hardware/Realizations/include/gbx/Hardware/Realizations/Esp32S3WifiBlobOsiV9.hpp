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

#include "gbx/Foundation/Status.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9Types.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiExtended.hpp"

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
void BindWifiBlobOsiRuntime(Esp32S3WifiOsiExtended* extended,
                            const WifiBlobIrqCallbacks& irqCallbacks = {}) noexcept;

[[nodiscard]] EspWifiOsiFuncsV9* GetWifiOsiFuncsV9() noexcept;
[[nodiscard]] EspWifiInitConfig BuildDefaultWifiInitConfig() noexcept;
[[nodiscard]] Esp32S3WifiOsiExtended* GetBoundWifiBlobOsi() noexcept;

// High-level radio blob lifecycle & Ethernet II SPSC netif bridge.
class Esp32S3WifiBlobBridge
{
public:
    static constexpr std::size_t kRxRingCapacity = 8U;
    static constexpr std::size_t kTxRingCapacity = 4U;

    using NetifRxSink = void (*)(void* ctx, std::span<const std::uint8_t> ethFrame) noexcept;

    Esp32S3WifiBlobBridge() noexcept = default;

    [[nodiscard]] foundation::Status Initialize(const EspWifiInitConfig& config) noexcept;
    [[nodiscard]] foundation::Status TransmitFrame(std::span<const std::uint8_t> ethFrame) noexcept;
    std::size_t DrainRxToNetif(NetifRxSink sink, void* ctx) noexcept;
    [[nodiscard]] bool InjectRxFrameForTest(std::span<const std::uint8_t> ethFrame) noexcept;
    [[nodiscard]] std::size_t PopLoopbackTxForTest(std::span<std::uint8_t> outFrame) noexcept;
    [[nodiscard]] bool IsInitialized() const noexcept { return m_initialized; }
    [[nodiscard]] std::uint32_t RxFrames() const noexcept { return m_rxFrames; }
    [[nodiscard]] std::uint32_t TxFrames() const noexcept { return m_txFrames; }

    static int OnDriverStaRx(void* buffer, std::uint16_t len, void* eb) noexcept;

private:
    WifiBlobFrameRing<kRxRingCapacity> m_rxRing{};
    WifiBlobFrameRing<kTxRingCapacity> m_txRing{};
    std::array<std::uint8_t, WifiBlobFrameSlot::kMaxFrameBytes> m_drainScratch{};
    std::uint32_t m_rxFrames{0U};
    std::uint32_t m_txFrames{0U};
    bool m_initialized{false};
};

// Implemented in Esp32S3WifiPhyInit.cpp (zero-heap ESP32-S3 PHY init data + critical sections).
[[nodiscard]] foundation::Status InitEsp32S3RadioPhy() noexcept;

} // namespace gbx::hardware::realizations
