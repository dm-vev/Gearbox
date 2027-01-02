/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Architecture ISA (World0)
 * Module: GbxKernelArchitecture
 * File:   XtensaInterruptRouter.cpp
 *
 * Implementation of dual-core interrupt matrix mapping and FROM_CPU cross-core
 * IPI signaling over the abstract register-bus interface.
 */

#include "gbx/Kernel/Architecture/Isa/Xtensa/XtensaInterruptRouter.hpp"

namespace gbx::kernel::architecture::isa::xtensa
{

std::uint32_t XtensaInterruptRouter::ReadReg(std::uint32_t address) const noexcept
{
    if (m_bus != nullptr)
    {
        return m_bus->ReadU32(address);
    }
#if defined(__XTENSA__)
    return *reinterpret_cast<volatile const std::uint32_t*>(static_cast<std::uintptr_t>(address));
#else
    (void)address;
    return 0U;
#endif
}

void XtensaInterruptRouter::WriteReg(std::uint32_t address, std::uint32_t value) noexcept
{
    if (m_bus != nullptr)
    {
        m_bus->WriteU32(address, value);
        return;
    }
#if defined(__XTENSA__)
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(address)) = value;
#else
    (void)address;
    (void)value;
#endif
}

foundation::Status XtensaInterruptRouter::RoutePeripheral(std::uint16_t sourceId,
                                                          std::uint8_t coreId,
                                                          std::uint8_t cpuIntLine) noexcept
{
    if (sourceId >= kMaxSources || coreId >= kMaxCores || cpuIntLine >= kCpuIntCount ||
        ((0xDFFE373FU & (1U << cpuIntLine)) == 0U))
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::uint32_t regAddr = MapRegisterAddress(sourceId, coreId);
    WriteReg(regAddr, static_cast<std::uint32_t>(cpuIntLine & 0x1FU));
    m_routeTable[coreId][sourceId] = cpuIntLine;

    return foundation::Status::ok();
}

foundation::Status XtensaInterruptRouter::UnroutePeripheral(std::uint16_t sourceId,
                                                            std::uint8_t coreId) noexcept
{
    if (sourceId >= kMaxSources || coreId >= kMaxCores)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::uint32_t regAddr = MapRegisterAddress(sourceId, coreId);
    WriteReg(regAddr, static_cast<std::uint32_t>(kUnmappedCpuInt));
    m_routeTable[coreId][sourceId] = kUnmappedCpuInt;

    return foundation::Status::ok();
}

foundation::Status XtensaInterruptRouter::RaiseCrossCoreIpi(std::uint8_t ipiChannel) noexcept
{
    if (ipiChannel >= kMaxIpiChannels)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    WriteReg(IpiRegisterAddress(ipiChannel), 1U);
#if !defined(__XTENSA__)
    __atomic_store_n(&m_ipiPending[ipiChannel], true, __ATOMIC_RELEASE);
#endif
    return foundation::Status::ok();
}

foundation::Status XtensaInterruptRouter::AcknowledgeCrossCoreIpi(std::uint8_t ipiChannel) noexcept
{
    if (ipiChannel >= kMaxIpiChannels)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    WriteReg(IpiRegisterAddress(ipiChannel), 0U);
#if !defined(__XTENSA__)
    __atomic_store_n(&m_ipiPending[ipiChannel], false, __ATOMIC_RELEASE);
#endif
    return foundation::Status::ok();
}

InterruptRouteEntry XtensaInterruptRouter::QueryRoute(std::uint16_t sourceId,
                                                      std::uint8_t coreId) const noexcept
{
    if (sourceId >= kMaxSources || coreId >= kMaxCores)
    {
        return InterruptRouteEntry{};
    }
    return InterruptRouteEntry{
        sourceId,
        coreId,
        m_routeTable[coreId][sourceId],
        m_routeTable[coreId][sourceId] != kUnmappedCpuInt,
    };
}

bool XtensaInterruptRouter::IsIpiPending(std::uint8_t ipiChannel) const noexcept
{
    if (ipiChannel >= kMaxIpiChannels)
        return false;
#if !defined(__XTENSA__)
    if (!m_bus)
        return __atomic_load_n(&m_ipiPending[ipiChannel], __ATOMIC_ACQUIRE);
#endif
    return (ReadReg(IpiRegisterAddress(ipiChannel)) & 1U) != 0U;
}

void XtensaInterruptRouter::Reset() noexcept
{
    for (std::uint8_t core = 0; core < kMaxCores; ++core)
        for (std::uint16_t src = 0; src < kMaxSources; ++src)
            if (m_routeTable[core][src] != kUnmappedCpuInt)
                (void)UnroutePeripheral(src, core);
    for (std::uint8_t i = 0; i < kMaxIpiChannels; ++i)
        (void)AcknowledgeCrossCoreIpi(i);
}

} // namespace gbx::kernel::architecture::isa::xtensa
