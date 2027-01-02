/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Architecture ISA (World0)
 * Module: GbxKernelArchitecture
 * File:   XtensaInterruptRouter.hpp
 *
 * Dual-core Xtensa LX7 peripheral interrupt matrix router and cross-core IPI
 * controller with an injectable register-bus seam for host unit testing.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero SoC ABI includes so ISA layer isolation invariants stay strict.
 *
 * Concurrency:
 *   - Callers serialize routing updates during boot or under an IRQ-safe lock.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Status.hpp"

namespace gbx::kernel::architecture::isa::xtensa
{

// Register-bus seam allowing pure unit testing of dual-core interrupt matrix routing on Host
// while compiling to direct MMIO on Xtensa LX7 ESP32-S3 silicon.
class IInterruptRouterRegisterBus
{
public:
    virtual ~IInterruptRouterRegisterBus() = default;
    [[nodiscard]] virtual std::uint32_t ReadU32(std::uint32_t address) const noexcept = 0;
    virtual void WriteU32(std::uint32_t address, std::uint32_t value) noexcept = 0;
};

struct InterruptRouteEntry
{
    std::uint16_t sourceId{0U};
    std::uint8_t coreId{0U};
    std::uint8_t cpuIntLine{0U};
    bool enabled{false};
};

// Dual-core Xtensa LX7 peripheral interrupt matrix router and cross-core IPI controller.
// Uses verified ESP32-S3 register offsets without depending on SoC ABI headers so ISA layer
// isolation invariants remain strictly clean.
class XtensaInterruptRouter
{
public:
    static constexpr std::size_t kMaxCores = 2U;
    static constexpr std::size_t kMaxSources = 99U;
    static constexpr std::uint8_t kCpuIntCount = 32U;
    static constexpr std::uint8_t kUnmappedCpuInt = 16U; // Disabled internal dummy line
    static constexpr std::uint8_t kMaxIpiChannels = 4U;

    static constexpr std::uint32_t kIntrMatrixCore0Base = 0x600C2000U;
    static constexpr std::uint32_t kIntrMatrixCore1Base = 0x600C2800U;
    static constexpr std::uint32_t kSystemCpuIntrFromCpu0Reg = 0x600C0030U;

    XtensaInterruptRouter() noexcept
    {
        for (auto& routes : m_routeTable)
            routes.fill(kUnmappedCpuInt);
    }

    void SetRegisterBus(IInterruptRouterRegisterBus* bus) noexcept { m_bus = bus; }

    [[nodiscard]] foundation::Status RoutePeripheral(std::uint16_t sourceId, std::uint8_t coreId,
                                                     std::uint8_t cpuIntLine) noexcept;
    [[nodiscard]] foundation::Status UnroutePeripheral(std::uint16_t sourceId,
                                                       std::uint8_t coreId) noexcept;
    [[nodiscard]] foundation::Status RaiseCrossCoreIpi(std::uint8_t ipiChannel) noexcept;
    [[nodiscard]] foundation::Status AcknowledgeCrossCoreIpi(std::uint8_t ipiChannel) noexcept;

    [[nodiscard]] InterruptRouteEntry QueryRoute(std::uint16_t sourceId,
                                                 std::uint8_t coreId) const noexcept;
    [[nodiscard]] bool IsIpiPending(std::uint8_t ipiChannel) const noexcept;
    [[nodiscard]] static constexpr std::uint32_t MapRegisterAddress(std::uint16_t sourceId,
                                                                    std::uint8_t coreId) noexcept
    {
        const std::uint32_t base = (coreId == 0U) ? kIntrMatrixCore0Base : kIntrMatrixCore1Base;
        return base + (static_cast<std::uint32_t>(sourceId) * 4U);
    }
    [[nodiscard]] static constexpr std::uint32_t IpiRegisterAddress(std::uint8_t channel) noexcept
    {
        return kSystemCpuIntrFromCpu0Reg + (static_cast<std::uint32_t>(channel) * 4U);
    }

    void Reset() noexcept;

private:
    [[nodiscard]] std::uint32_t ReadReg(std::uint32_t address) const noexcept;
    void WriteReg(std::uint32_t address, std::uint32_t value) noexcept;

    IInterruptRouterRegisterBus* m_bus{nullptr};
    std::array<std::array<std::uint8_t, kMaxSources>, kMaxCores> m_routeTable{};

#if !defined(__XTENSA__)
    std::array<bool, kMaxIpiChannels> m_ipiPending{};
#endif
};

} // namespace gbx::kernel::architecture::isa::xtensa
