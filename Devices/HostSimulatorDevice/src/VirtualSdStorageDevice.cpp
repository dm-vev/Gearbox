/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Devices (Host Simulator)
 * Module: GbxDeviceHostSimulator
 * File:   VirtualSdStorageDevice.cpp
 *
 * Implementation of the virtual SD card block adapter delegating sector I/O to
 * an injectable `IBlockStorageBackend` while tracking media generation and stats.
 */

#include "gbx/Devices/HostSimulatorDevice/VirtualSdStorageDevice.hpp"

namespace gbx::devices::host_simulator
{

using hardware::abstract::BlockCardIdentification;
using hardware::abstract::BlockMediaKind;
using hardware::abstract::BlockStorageGeometry;
using hardware::abstract::BlockStorageStatistics;
using hardware::abstract::HardwarePowerState;

VirtualSdStorageDevice::VirtualSdStorageDevice(IBlockStorageBackend* backend) noexcept
    : m_backend(backend)
{
    if (m_backend != nullptr)
    {
        m_generation = 1U;
        m_stats.media_insertion_count = 1U;
    }
}

void VirtualSdStorageDevice::AttachBackend(IBlockStorageBackend* backend) noexcept
{
    const bool hadMedia = (m_backend != nullptr);
    m_backend = backend;
    if (hadMedia)
    {
        ++m_stats.media_removal_count;
    }
    if (m_backend != nullptr)
    {
        ++m_generation;
        ++m_stats.media_insertion_count;
    }
}

foundation::Status VirtualSdStorageDevice::initialize() noexcept
{
    m_powerState = HardwarePowerState::Active;
    return foundation::Status::ok();
}

foundation::Status VirtualSdStorageDevice::set_power_state(HardwarePowerState targetState) noexcept
{
    m_powerState = targetState;
    return foundation::Status::ok();
}

HardwarePowerState VirtualSdStorageDevice::power_state() const noexcept
{
    return m_powerState;
}

bool VirtualSdStorageDevice::is_media_present() const noexcept
{
    return m_backend != nullptr;
}

bool VirtualSdStorageDevice::is_write_protected() const noexcept
{
    return (m_backend == nullptr) ? true : m_backend->IsReadOnly();
}

std::uint32_t VirtualSdStorageDevice::media_generation() const noexcept
{
    return m_generation;
}

foundation::Expected<std::uint32_t> VirtualSdStorageDevice::probe_media() noexcept
{
    return m_generation;
}

BlockStorageGeometry VirtualSdStorageDevice::geometry() const noexcept
{
    BlockStorageGeometry geom{};
    if (m_backend != nullptr)
    {
        geom.block_size_bytes = m_backend->BlockSizeBytes();
        geom.total_blocks = m_backend->TotalBlocks();
        geom.removable_media = true;
        geom.read_only = m_backend->IsReadOnly();
    }
    return geom;
}

foundation::Status VirtualSdStorageDevice::read_card_identification(
    BlockCardIdentification& outIdentification) const noexcept
{
    if (m_backend == nullptr)
    {
        return foundation::StatusCode::MediaRemoved;
    }
    outIdentification = {};
    outIdentification.media_kind = BlockMediaKind::VirtualDiskImage;
    outIdentification.oem_application_id = {'G', 'B', '\0'};
    outIdentification.product_name = {'V', 'S', 'D', '0', '1', '\0'};
    outIdentification.serial_number = 0x6B000001U;
    outIdentification.supports_erase_trim = true;
    return foundation::Status::ok();
}

foundation::Status VirtualSdStorageDevice::read_blocks(std::uint64_t firstBlock,
                                                       std::size_t blockCount,
                                                       std::span<std::uint8_t> destination) noexcept
{
    if (m_backend == nullptr)
    {
        return foundation::StatusCode::MediaRemoved;
    }
    const foundation::Status status = m_backend->ReadBlocks(firstBlock, blockCount, destination);
    if (status.is_ok())
    {
        m_stats.blocks_read += blockCount;
    }
    return status;
}

foundation::Status
VirtualSdStorageDevice::write_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                                     std::span<const std::uint8_t> source) noexcept
{
    if (m_backend == nullptr)
    {
        return foundation::StatusCode::MediaRemoved;
    }
    const foundation::Status status = m_backend->WriteBlocks(firstBlock, blockCount, source);
    if (status.is_ok())
    {
        m_stats.blocks_written += blockCount;
    }
    return status;
}

foundation::Status VirtualSdStorageDevice::erase_blocks(std::uint64_t firstBlock,
                                                        std::size_t blockCount) noexcept
{
    if (m_backend == nullptr)
    {
        return foundation::StatusCode::MediaRemoved;
    }
    const foundation::Status status = m_backend->EraseBlocks(firstBlock, blockCount);
    if (status.is_ok())
    {
        m_stats.blocks_erased += blockCount;
    }
    return status;
}

foundation::Status VirtualSdStorageDevice::flush() noexcept
{
    if (m_backend == nullptr)
    {
        return foundation::StatusCode::MediaRemoved;
    }
    return m_backend->Flush();
}

BlockStorageStatistics VirtualSdStorageDevice::statistics() const noexcept
{
    return m_stats;
}

} // namespace gbx::devices::host_simulator
