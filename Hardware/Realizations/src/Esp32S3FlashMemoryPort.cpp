/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3FlashMemoryPort.cpp
 *
 * Deterministic host/test NOR flash port modeling erase=0xFF, program=bitwise AND,
 * and deterministic power-cut fault injection after N operations or N bytes.
 */

#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{
namespace
{

using foundation::Status;
using foundation::StatusCode;

} // namespace

MemoryNorFlashPort::MemoryNorFlashPort(std::span<std::uint8_t> backingBuffer,
                                       std::uint32_t sectorBytes,
                                       std::uint32_t baseOffsetBytes) noexcept
    : m_buffer(backingBuffer)
    , m_sectorBytes((sectorBytes == 0U) ? kDefaultSectorBytes : sectorBytes)
    , m_baseOffsetBytes(baseOffsetBytes)
{
}

void MemoryNorFlashPort::ResetErased() noexcept
{
    if (!m_buffer.empty())
    {
        std::memset(m_buffer.data(), 0xFF, m_buffer.size());
    }
    ClearPowerCut();
    m_programOps = 0ULL;
    m_eraseOps = 0ULL;
}

void MemoryNorFlashPort::ArmPowerCutAfterOps(std::uint32_t remainingWriteEraseOps) noexcept
{
    m_powerCutOpsArmed = true;
    m_powerCutOpsRemaining = remainingWriteEraseOps;
    m_powerCutTriggered = false;
}

void MemoryNorFlashPort::ArmPowerCutAfterBytes(std::uint32_t remainingProgramBytes) noexcept
{
    m_powerCutBytesArmed = true;
    m_powerCutBytesRemaining = remainingProgramBytes;
    m_powerCutTriggered = false;
}

void MemoryNorFlashPort::ClearPowerCut() noexcept
{
    m_powerCutOpsArmed = false;
    m_powerCutBytesArmed = false;
    m_powerCutOpsRemaining = 0U;
    m_powerCutBytesRemaining = 0U;
    m_powerCutTriggered = false;
}

Status MemoryNorFlashPort::ReadBytes(std::uint32_t offsetBytes,
                                     std::span<std::uint8_t> dst) noexcept
{
    if (offsetBytes > m_buffer.size() || dst.size() > (m_buffer.size() - offsetBytes))
    {
        return StatusCode::OutOfRange;
    }
    if (!dst.empty())
    {
        std::memcpy(dst.data(), m_buffer.data() + offsetBytes, dst.size());
    }
    return Status::ok();
}

Status MemoryNorFlashPort::ProgramBytes(std::uint32_t offsetBytes,
                                        std::span<const std::uint8_t> src) noexcept
{
    if (offsetBytes > m_buffer.size() || src.size() > (m_buffer.size() - offsetBytes))
    {
        return StatusCode::OutOfRange;
    }
    if (m_powerCutTriggered || (m_powerCutOpsArmed && m_powerCutOpsRemaining == 0U))
    {
        m_powerCutTriggered = true;
        return StatusCode::HardwareFault;
    }
    if (m_powerCutOpsArmed)
    {
        --m_powerCutOpsRemaining;
    }
    for (std::size_t i = 0U; i < src.size(); ++i)
    {
        if (m_powerCutBytesArmed && m_powerCutBytesRemaining == 0U)
        {
            m_powerCutTriggered = true;
            return StatusCode::HardwareFault;
        }
        if (m_powerCutBytesArmed)
        {
            --m_powerCutBytesRemaining;
        }
        // NOR flash programming can only clear 1-bits to 0-bits until the sector is erased.
        m_buffer[offsetBytes + i] = static_cast<std::uint8_t>(m_buffer[offsetBytes + i] & src[i]);
    }
    ++m_programOps;
    return Status::ok();
}

Status MemoryNorFlashPort::EraseSector(std::uint32_t sectorIndex) noexcept
{
    const std::uint64_t byteOffset = static_cast<std::uint64_t>(sectorIndex) * m_sectorBytes;
    if (byteOffset >= m_buffer.size() || (m_buffer.size() - byteOffset) < m_sectorBytes)
    {
        return StatusCode::OutOfRange;
    }
    if (m_powerCutTriggered || (m_powerCutOpsArmed && m_powerCutOpsRemaining == 0U))
    {
        m_powerCutTriggered = true;
        return StatusCode::HardwareFault;
    }
    if (m_powerCutOpsArmed)
    {
        --m_powerCutOpsRemaining;
    }
    std::memset(m_buffer.data() + byteOffset, 0xFF, m_sectorBytes);
    ++m_eraseOps;
    return Status::ok();
}

} // namespace gbx::hardware::realizations
