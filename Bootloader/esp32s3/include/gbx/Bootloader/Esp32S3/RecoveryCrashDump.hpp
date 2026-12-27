/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   RecoveryCrashDump.hpp
 *
 * Standalone Tier-2 panic slot and MinidumpCodec frame decoder for Recovery:
 * reads CRC-32 sealed 512-byte panic packets from RTC_SLOW_MEM (0x50000000)
 * or reserved Flash sector 0x01F000 with zero Kernel/ dependency, populates
 * CrashDumpSummary (with EXCCAUSE and reset names), and logs registers.
 */

#pragma once

#include <array>
#include <cstring>
#include <span>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/RecoveryRenderer.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::bootloader::esp32s3::diagnostics
{

inline constexpr u32 kPanicSlotMagic = 0x504E4336U; // "PNC6"
inline constexpr usize kPanicSlotBytes = 512U;
inline constexpr usize kPanicPayloadMaxBytes = 484U;
inline constexpr u32 kPanicReservedFlashOffset = 0x01F000U;
inline constexpr u32 kRtcSlowMemBase = 0x50000000U;
inline constexpr u32 kCrashMinidumpMagic = 0x48535243U; // "CRSH"
inline constexpr u32 kMinidumpSchemaVersion = 1U;
inline constexpr usize kMinidumpHeaderBytes = 12U;
inline constexpr usize kMinidumpTrailerBytes = 4U;
inline constexpr u32 kMinidumpMaxBacktrace = 16U;
inline constexpr u32 kMinidumpMaxArchRegBytes = 128U;

/// Decoded Tier-2 crash minidump metadata extracted for UI and serial logs.
struct DecodedPanicInfo
{
    u32 sequence{0U};
    u32 faultCause{0U};
    u32 resetReason{0U};
    u32 faultReason{0U};
    u32 coreId{0U};
    u32 faultPc{0U};
    u32 stackPointer{0U};
    u32 faultAddress{0U};
    u32 backtraceDepth{0U};
    std::array<u32, 4> backtraceTop{};
    u32 archRegBytes{0U};
    std::array<u32, 4> archRegs{};
    char processName[24]{};
};

[[nodiscard]] inline const char* ExceptionCauseName(u32 cause) noexcept
{
    switch (cause)
    {
    case 0U:
        return "IllegalInst";
    case 1U:
        return "Syscall";
    case 2U:
        return "InstrFetchErr";
    case 3U:
        return "LoadStoreErr";
    case 6U:
        return "DivByZero";
    case 9U:
        return "LoadStoreAlign";
    case 20U:
        return "InstrFetchProh";
    case 28U:
        return "LoadProhibit";
    case 29U:
        return "StoreProhibit";
    case 0xFFFFU:
        return "WatchdogPanic";
    default:
        return "Fault";
    }
}

[[nodiscard]] inline const char* ResetReasonName(u32 reason) noexcept
{
    switch (reason)
    {
    case 1U:
        return "PowerOn";
    case 3U:
        return "SwSysReset";
    case 5U:
        return "DeepSleep";
    case 7U:
        return "Tg0WdtSys";
    case 8U:
        return "Tg1WdtSys";
    case 9U:
        return "RtcWdtSys";
    case 12U:
        return "SwCpuReset";
    case 15U:
        return "BrownOut";
    case 16U:
        return "RtcWdtRtc";
    case 18U:
        return "SuperWdt";
    case 21U:
        return "UsbUart";
    default:
        return "Unknown";
    }
}

[[nodiscard]] inline bool ReadLeU32(foundation::BinaryReader& r, u32& out) noexcept
{
    const auto res = r.ReadU32();
    if (!res.has_value())
    {
        return false;
    }
    out = res.value();
    return true;
}

[[nodiscard]] inline bool ReadLeU64(foundation::BinaryReader& r, u64& out) noexcept
{
    const auto res = r.ReadU64();
    if (!res.has_value())
    {
        return false;
    }
    out = res.value();
    return true;
}

[[nodiscard]] inline bool DecodeMinidumpBody(foundation::BinaryReader& body,
                                             DecodedPanicInfo& out) noexcept
{
    u32 structSize = 0U;
    u32 pid = 0U;
    u32 tid = 0U;
    u64 tsNs = 0U;
    u64 pc = 0U;
    u64 sp = 0U;
    u64 faultAddr = 0U;
    if (!ReadLeU32(body, structSize) || !ReadLeU32(body, pid) || !ReadLeU32(body, tid) ||
        !ReadLeU32(body, out.faultReason) || !ReadLeU32(body, out.coreId) ||
        !ReadLeU64(body, tsNs) || !ReadLeU64(body, pc) || !ReadLeU64(body, sp) ||
        !ReadLeU64(body, faultAddr) || structSize == 0U)
    {
        return false;
    }
    out.faultPc = static_cast<u32>(pc & 0xFFFFFFFFULL);
    out.stackPointer = static_cast<u32>(sp & 0xFFFFFFFFULL);
    out.faultAddress = static_cast<u32>(faultAddr & 0xFFFFFFFFULL);
    const auto nameRes = body.ReadLengthPrefixedString();
    if (!nameRes.has_value() || nameRes.value().size() >= 32U)
    {
        return false;
    }
    CopyString(out.processName, sizeof(out.processName), nameRes.value());
    if (!ReadLeU32(body, out.backtraceDepth) || out.backtraceDepth > kMinidumpMaxBacktrace)
    {
        return false;
    }
    for (u32 i = 0U; i < out.backtraceDepth; ++i)
    {
        u64 addr = 0U;
        if (!ReadLeU64(body, addr))
        {
            return false;
        }
        if (i < out.backtraceTop.size())
        {
            out.backtraceTop[i] = static_cast<u32>(addr & 0xFFFFFFFFULL);
        }
    }
    u32 archTag = 0U;
    if (!ReadLeU32(body, archTag) || !ReadLeU32(body, out.archRegBytes) ||
        out.archRegBytes > kMinidumpMaxArchRegBytes)
    {
        return false;
    }
    const auto regSpan = body.SliceBytes(out.archRegBytes);
    if (!regSpan.has_value() || !body.IsAtEnd())
    {
        return false;
    }
    for (usize i = 0U; i < out.archRegs.size() && (i + 1U) * 4U <= regSpan.value().size(); ++i)
    {
        out.archRegs[i] = foundation::read_little_endian_u32(regSpan.value().data() + (i * 4U));
    }
    return true;
}

[[nodiscard]] inline bool DecodeMinidumpFrame(std::span<const u8> frame,
                                              DecodedPanicInfo& out) noexcept
{
    if (frame.size() < kMinidumpHeaderBytes + kMinidumpTrailerBytes)
    {
        return false;
    }
    foundation::BinaryReader hdr{frame.subspan(0U, kMinidumpHeaderBytes)};
    u32 magic = 0U;
    u32 version = 0U;
    u32 payloadBytes = 0U;
    u32 storedCrc = 0U;
    if (!ReadLeU32(hdr, magic) || !ReadLeU32(hdr, version) || !ReadLeU32(hdr, payloadBytes) ||
        magic != kCrashMinidumpMagic || version != kMinidumpSchemaVersion)
    {
        return false;
    }
    const usize crcOff = kMinidumpHeaderBytes + static_cast<usize>(payloadBytes);
    if (crcOff + kMinidumpTrailerBytes != frame.size())
    {
        return false;
    }
    foundation::BinaryReader trailer{frame.subspan(crcOff, kMinidumpTrailerBytes)};
    if (!ReadLeU32(trailer, storedCrc) ||
        storedCrc != foundation::Crc32::Compute(frame.subspan(0U, crcOff)))
    {
        return false;
    }
    foundation::BinaryReader body{frame.subspan(kMinidumpHeaderBytes, payloadBytes)};
    return DecodeMinidumpBody(body, out);
}

[[nodiscard]] inline bool DecodePanicSlot(std::span<const u8> raw, DecodedPanicInfo& out) noexcept
{
    out = {};
    if (raw.size() < kPanicSlotBytes)
    {
        return false;
    }
    const u32 magic = foundation::read_little_endian_u32(raw.data() + 0U);
    const u32 seq = foundation::read_little_endian_u32(raw.data() + 4U);
    const u32 payloadLen = foundation::read_little_endian_u32(raw.data() + 8U);
    const u32 cause = foundation::read_little_endian_u32(raw.data() + 12U);
    const u32 reset = foundation::read_little_endian_u32(raw.data() + 16U);
    const u32 storedCrc = foundation::read_little_endian_u32(raw.data() + 508U);
    if (magic != kPanicSlotMagic || payloadLen == 0U || payloadLen > kPanicPayloadMaxBytes ||
        storedCrc != foundation::Crc32::Compute(raw.subspan(0U, 508U)))
    {
        return false;
    }
    out.sequence = seq;
    out.faultCause = cause;
    out.resetReason = reset;
    return DecodeMinidumpFrame(raw.subspan(24U, payloadLen), out);
}

inline void LogDecodedPanic(HardwareBringup& hw, const char* source,
                            const DecodedPanicInfo& info) noexcept
{
    hw.Log("[Recovery] Panic dump (");
    hw.Log(source);
    hw.Log(") PC=");
    hw.LogHex(info.faultPc);
    hw.Log(" SP=");
    hw.LogHex(info.stackPointer);
    hw.Log(" CAUSE=");
    hw.LogHex(info.faultCause);
    hw.Log(" (");
    hw.Log(ExceptionCauseName(info.faultCause));
    hw.Log(") RESET=");
    hw.LogLine(ResetReasonName(info.resetReason));
    hw.Log("[Recovery]   R0=");
    hw.LogHex(info.archRegs[0]);
    hw.Log(" R1=");
    hw.LogHex(info.archRegs[1]);
    hw.Log(" BT0=");
    hw.LogHex(info.backtraceTop[0]);
    hw.Log(" BT1=");
    hw.LogHex(info.backtraceTop[1]);
    hw.LogLine("");
}

inline void LoadCrashDumpIntoState(IBootFlashStorage& flash, HardwareBringup& hw,
                                   RecoveryRenderState& state) noexcept
{
    std::array<u8, kPanicSlotBytes> raw{};
    DecodedPanicInfo info{};
    const char* source = nullptr;
#if defined(__XTENSA__)
    const volatile auto* rtcMem =
        reinterpret_cast<const volatile u8*>(static_cast<uintptr_t>(kRtcSlowMemBase));
    for (usize i = 0U; i < raw.size(); ++i)
    {
        raw[i] = rtcMem[i];
    }
    if (DecodePanicSlot(raw, info))
    {
        source = "RTC_SLOW_MEM";
    }
#endif
    if (source == nullptr &&
        flash.Read(kPanicReservedFlashOffset, raw.data(), raw.size()).is_ok() &&
        DecodePanicSlot(raw, info))
    {
        source = "FLASH_0x01F000";
    }
    if (source != nullptr)
    {
        state.crashDump.present = true;
        state.crashDump.slot = (state.bcbValid && state.bcb.last_crash_slot != kBootSlotNone)
                                   ? state.bcb.last_crash_slot
                                   : static_cast<u8>(state.ota.active_slot);
        state.crashDump.fault_pc = info.faultPc;
        state.crashDump.exception_cause = info.faultCause;
        state.crashDump.reset_reason = info.resetReason;
        CopyString(state.crashDump.process_name, sizeof(state.crashDump.process_name),
                   (info.processName[0] != '\0') ? info.processName : "Kernel");
        CopyString(state.crashDump.exception_name, sizeof(state.crashDump.exception_name),
                   ExceptionCauseName(info.faultCause));
        CopyString(state.crashDump.reset_name, sizeof(state.crashDump.reset_name),
                   ResetReasonName(info.resetReason));
        LogDecodedPanic(hw, source, info);
        return;
    }
    if (state.bcbValid && state.bcb.last_crash_slot != kBootSlotNone)
    {
        state.crashDump.present = true;
        state.crashDump.slot = state.bcb.last_crash_slot;
        state.crashDump.fault_pc = state.bcb.last_fault_pc;
        state.crashDump.exception_cause = state.bcb.last_exception_cause;
        state.crashDump.reset_reason = state.bcb.last_reset_reason;
        std::memcpy(state.crashDump.process_name, state.bcb.last_process_name,
                    sizeof(state.crashDump.process_name));
        CopyString(state.crashDump.exception_name, sizeof(state.crashDump.exception_name),
                   ExceptionCauseName(state.bcb.last_exception_cause));
        CopyString(state.crashDump.reset_name, sizeof(state.crashDump.reset_name),
                   ResetReasonName(state.bcb.last_reset_reason));
    }
}

} // namespace gbx::bootloader::esp32s3::diagnostics
