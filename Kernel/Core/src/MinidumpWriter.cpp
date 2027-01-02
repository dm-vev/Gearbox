/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Core (World0)
 * Module: GbxKernelCore
 * File:   MinidumpWriter.cpp
 *
 * Implementation of two-tier World1 fault ring persistence, raw 512-byte World0
 * panic slot serialization, boot-metadata field extraction, and next-boot harvest.
 */

#include "gbx/Kernel/Core/MinidumpWriter.hpp"

#include <cstring>

#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Kernel/Core/MinidumpCodec.hpp"

namespace gbx::kernel::core
{

MinidumpWriter::MinidumpWriter(const MinidumpStorageHooks& hooks) noexcept
    : m_hooks(hooks)
{
}

std::string_view MinidumpWriter::FormatCrashPath(std::string_view prefix, std::uint32_t slotOrSeq,
                                                 std::span<char> scratch) noexcept
{
    constexpr std::string_view kSuffix = ".dmp";
    std::array<char, 12> digits{};
    std::size_t digitCount = 0U;
    std::uint32_t value = slotOrSeq;
    do
    {
        digits[digitCount++] = static_cast<char>('0' + (value % 10U));
        value /= 10U;
    } while (value != 0U && digitCount < digits.size());

    const std::size_t needed = prefix.size() + digitCount + kSuffix.size();
    if (needed > scratch.size())
    {
        return {};
    }
    std::size_t pos = 0U;
    std::memcpy(scratch.data() + pos, prefix.data(), prefix.size());
    pos += prefix.size();
    while (digitCount > 0U)
    {
        scratch[pos++] = digits[--digitCount];
    }
    std::memcpy(scratch.data() + pos, kSuffix.data(), kSuffix.size());
    pos += kSuffix.size();
    return std::string_view{scratch.data(), pos};
}

CrashBootMetaFields MinidumpWriter::ExtractBootMetaFields(const GbxCrashMinidump& dump,
                                                          std::uint32_t faultCause,
                                                          std::uint32_t resetReason,
                                                          std::uint8_t crashSlot) noexcept
{
    CrashBootMetaFields fields{};
    fields.lastCrashSlot = crashSlot;
    fields.lastFaultPc = static_cast<std::uint32_t>(dump.instruction_pointer & 0xFFFFFFFFULL);
    fields.lastExceptionCause = faultCause;
    fields.lastResetReason = resetReason;
    std::size_t copyLen = 0U;
    while (copyLen < sizeof(dump.process_name) && copyLen + 1U < fields.lastProcessName.size() &&
           dump.process_name[copyLen] != '\0')
    {
        fields.lastProcessName[copyLen] = dump.process_name[copyLen];
        ++copyLen;
    }
    fields.lastProcessName[copyLen] = '\0';
    return fields;
}

bool MinidumpWriter::VerifyPanicPacket(std::span<const std::uint8_t> rawBytes,
                                       PanicSlotPacket& outPacket) noexcept
{
    if (rawBytes.size() < sizeof(PanicSlotPacket))
    {
        return false;
    }
    std::memcpy(&outPacket, rawBytes.data(), sizeof(PanicSlotPacket));
    if (outPacket.magic != kPanicSlotMagic || outPacket.payloadLength == 0U ||
        outPacket.payloadLength > outPacket.payload.size())
    {
        return false;
    }
    const std::uint32_t expectedCrc =
        foundation::Crc32::Compute(rawBytes.subspan(0U, offsetof(PanicSlotPacket, crc32)));
    return expectedCrc == outPacket.crc32;
}

foundation::Expected<MinidumpWriteResult>
MinidumpWriter::WriteWorld1FaultDump(const GbxCrashMinidump& dump) noexcept
{
    if (m_hooks.writeFile == nullptr)
    {
        return foundation::Status{foundation::StatusCode::NotSupported};
    }
    std::array<std::uint8_t, 512> encoded{};
    const auto ser = MinidumpCodec::Serialize(dump, encoded);
    if (!ser.has_value())
    {
        return ser.error();
    }
    const std::uint32_t seq = m_world1Seq++;
    const auto slot = static_cast<std::uint8_t>(seq % kWorld1CrashRingSlots);
    const std::span<const std::uint8_t> view{encoded.data(), ser.value()};

    std::array<char, 48> flashPathBuf{};
    const std::string_view flashPath = FormatCrashPath("/flash/crash/w1_", slot, flashPathBuf);
    const foundation::Status flashSt = m_hooks.writeFile(flashPath, view, m_hooks.context);
    if (!flashSt.is_ok())
    {
        return flashSt;
    }

    std::array<char, 48> sdPathBuf{};
    const std::string_view sdPath = FormatCrashPath("/sd/sys/crash/w1_", slot, sdPathBuf);
    const foundation::Status sdSt = m_hooks.writeFile(sdPath, view, m_hooks.context);
    return MinidumpWriteResult{seq, ser.value(), slot, sdSt.is_ok()};
}

foundation::Expected<std::uint32_t>
MinidumpWriter::RecordWorld0Panic(const GbxCrashMinidump& dump, std::uint32_t faultCause,
                                  std::uint32_t resetReason, std::uint8_t crashSlot) noexcept
{
    PanicSlotPacket packet{};
    const auto ser = MinidumpCodec::Serialize(dump, packet.payload);
    if (!ser.has_value())
    {
        return ser.error();
    }
    const std::uint32_t seq = m_kernelSeq++;
    packet.magic = kPanicSlotMagic;
    packet.sequence = seq;
    packet.payloadLength = static_cast<std::uint32_t>(ser.value());
    packet.faultCause = faultCause;
    packet.resetReason = resetReason;

    const std::span<const std::uint8_t> raw{reinterpret_cast<const std::uint8_t*>(&packet),
                                            sizeof(PanicSlotPacket)};
    packet.crc32 = foundation::Crc32::Compute(raw.subspan(0U, offsetof(PanicSlotPacket, crc32)));

    const bool rtcReady = m_hooks.rtcSlowPanicSlot.size() >= sizeof(PanicSlotPacket);
    if (rtcReady)
    {
        std::memcpy(m_hooks.rtcSlowPanicSlot.data(), raw.data(), sizeof(PanicSlotPacket));
    }
    if (m_hooks.writeRawSector)
    {
        const auto st = m_hooks.writeRawSector(kPanicReservedFlashOffset, raw, m_hooks.context);
        // The retained RTC copy is still usable after a warm reset. Report loss of Flash
        // redundancy.
        if (!st.is_ok())
            return st;
    }
    else if (!rtcReady)
        return foundation::Status{foundation::StatusCode::BufferTooSmall};
    if (m_hooks.updateBootMeta != nullptr)
    {
        const CrashBootMetaFields fields =
            ExtractBootMetaFields(dump, faultCause, resetReason, crashSlot);
        const foundation::Status metaSt = m_hooks.updateBootMeta(fields, m_hooks.context);
        if (!metaSt.is_ok())
        {
            return metaSt;
        }
    }
    return seq;
}

foundation::Status MinidumpWriter::LoadPendingPanicPacket(PanicSlotPacket& packet,
                                                          bool& clearFlash) const noexcept
{
    const bool rtc = VerifyPanicPacket(m_hooks.rtcSlowPanicSlot, packet);
    clearFlash = false;
    if (m_hooks.readRawSector)
    {
        std::array<std::uint8_t, kPanicSlotBytes> raw{};
        const auto st = m_hooks.readRawSector(kPanicReservedFlashOffset, raw, m_hooks.context);
        if (!st.is_ok())
            return st;
        // Only retire a matching Flash mirror. A different pending crash needs its own harvest.
        if (rtc)
            clearFlash = std::memcmp(raw.data(), &packet, raw.size()) == 0;
        else
            clearFlash = VerifyPanicPacket(raw, packet);
    }
    if (!rtc && !clearFlash)
        return foundation::StatusCode::ChecksumMismatch;
    return foundation::Status::ok();
}

foundation::Expected<MinidumpWriteResult> MinidumpWriter::HarvestPendingKernelPanic() noexcept
{
    PanicSlotPacket packet{};
    bool clearFlash = false;
    if (const auto st = LoadPendingPanicPacket(packet, clearFlash); !st.is_ok())
        return st;
    const std::span<const std::uint8_t> encoded{packet.payload.data(), packet.payloadLength};
    const auto decoded = MinidumpCodec::Deserialize(encoded);
    if (!decoded.has_value())
    {
        return decoded.error();
    }
    if (m_hooks.writeFile == nullptr)
    {
        return foundation::Status{foundation::StatusCode::NotSupported};
    }
    std::array<char, 48> flashPathBuf{};
    const std::string_view flashPath =
        FormatCrashPath("/flash/crash/kernel_", packet.sequence, flashPathBuf);
    const foundation::Status flashSt = m_hooks.writeFile(flashPath, encoded, m_hooks.context);
    if (!flashSt.is_ok())
    {
        return flashSt;
    }
    std::array<char, 48> sdPathBuf{};
    const std::string_view sdPath =
        FormatCrashPath("/sd/sys/crash/kernel_", packet.sequence, sdPathBuf);
    const foundation::Status sdSt = m_hooks.writeFile(sdPath, encoded, m_hooks.context);

    // The file is durable. Keep RTC available for a retry if Flash retirement fails.
    if (clearFlash)
    {
        if (!m_hooks.writeRawSector)
            return foundation::Status{foundation::StatusCode::NotSupported};
        const std::array<std::uint8_t, kPanicSlotBytes> zeros{};
        const auto st = m_hooks.writeRawSector(kPanicReservedFlashOffset, zeros, m_hooks.context);
        if (!st.is_ok())
            return st;
    }
    if (m_hooks.rtcSlowPanicSlot.size() >= sizeof(packet) &&
        std::memcmp(m_hooks.rtcSlowPanicSlot.data(), &packet, sizeof(packet)) == 0)
    {
        std::memset(m_hooks.rtcSlowPanicSlot.data(), 0, sizeof(packet));
    }
    if (packet.sequence >= m_kernelSeq)
    {
        m_kernelSeq = packet.sequence + 1U;
    }
    return MinidumpWriteResult{
        packet.sequence,
        packet.payloadLength,
        static_cast<std::uint8_t>(packet.sequence % kWorld1CrashRingSlots),
        sdSt.is_ok(),
    };
}

} // namespace gbx::kernel::core
