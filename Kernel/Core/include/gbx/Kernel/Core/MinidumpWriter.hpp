/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Core (World0)
 * Module: GbxKernelCore
 * File:   MinidumpWriter.hpp
 *
 * Two-tier crash persistence writer:
 *   - Tier 1 (World1 fault): CRC-32 sealed dump written to the 4-slot ring
 *     `/flash/crash/w1_<slot>.dmp` and mirrored to `/sd/sys/crash/` without reboot.
 *   - Tier 2 (World0 panic / WDT): raw 512-byte packet written directly into
 *     `RTC_SLOW_MEM` / reserved sector `0x01F000` (zero VFS calls in panic)
 *     and harvested exactly once on the following boot.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Hardware-independent: storage backends injected via `MinidumpStorageHooks`.
 *
 * Concurrency:
 *   - World0 panic path operates lock-free on pre-allocated stack storage.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Core/CrashReport.h"

namespace gbx::kernel::core
{

inline constexpr std::uint32_t kPanicSlotMagic = 0x504E4336U; // "PNC6"
inline constexpr std::size_t kPanicSlotBytes = 512U;
inline constexpr std::uint32_t kPanicReservedFlashOffset = 0x01F000U;
inline constexpr std::size_t kWorld1CrashRingSlots = 4U;

// Mirror of BootControlBlock crash fields without creating a Kernel -> Bootloader dependency.
struct CrashBootMetaFields
{
    std::uint8_t lastCrashSlot{0xFFU};
    std::uint32_t lastFaultPc{0U};
    std::uint32_t lastExceptionCause{0U};
    std::uint32_t lastResetReason{0U};
    std::array<char, 24> lastProcessName{};
};

// Fixed 512-byte raw packet stored in RTC_SLOW_MEM or reserved 4 KB sector 0x01F000 on World0
// panic.
struct alignas(8) PanicSlotPacket
{
    std::uint32_t magic{0U};
    std::uint32_t sequence{0U};
    std::uint32_t payloadLength{0U};
    std::uint32_t faultCause{0U};
    std::uint32_t resetReason{0U};
    std::uint32_t reserved{0U};
    std::array<std::uint8_t, 484> payload{};
    std::uint32_t crc32{0U};
};
static_assert(sizeof(PanicSlotPacket) == kPanicSlotBytes);

using WriteCrashFileFn = foundation::Status (*)(std::string_view path,
                                                std::span<const std::uint8_t> data,
                                                void* context) noexcept;
using WriteRawPanicSectorFn = foundation::Status (*)(std::uint32_t flashOffset,
                                                     std::span<const std::uint8_t> data,
                                                     void* context) noexcept;
using ReadRawPanicSectorFn = foundation::Status (*)(std::uint32_t flashOffset,
                                                    std::span<std::uint8_t> outData,
                                                    void* context) noexcept;
using UpdateBootMetaFn = foundation::Status (*)(const CrashBootMetaFields& fields,
                                                void* context) noexcept;

struct MinidumpStorageHooks
{
    WriteCrashFileFn writeFile{nullptr};
    WriteRawPanicSectorFn writeRawSector{nullptr};
    ReadRawPanicSectorFn readRawSector{nullptr};
    UpdateBootMetaFn updateBootMeta{nullptr};
    std::span<std::uint8_t> rtcSlowPanicSlot{};
    void* context{nullptr};
};

struct MinidumpWriteResult
{
    std::uint32_t sequence{0U};
    std::size_t encodedBytes{0U};
    std::uint8_t ringSlot{0U};
    bool mirroredToSd{false};
};

// Two-tier crash persistence per architecture memo (#12):
//   Tier 1 (World1 fault): /flash/crash/w1_<seq>.dmp + /sd/sys/crash/w1_<seq>.dmp (no reboot).
//   Tier 2 (World0 panic/WDT): raw 512 B packet in RTC_SLOW_MEM / 0x01F000, harvested on next boot.
class MinidumpWriter
{
public:
    explicit MinidumpWriter(const MinidumpStorageHooks& hooks = {}) noexcept;

    void SetHooks(const MinidumpStorageHooks& hooks) noexcept { m_hooks = hooks; }

    [[nodiscard]] foundation::Expected<MinidumpWriteResult>
    WriteWorld1FaultDump(const GbxCrashMinidump& dump) noexcept;

    [[nodiscard]] foundation::Expected<std::uint32_t>
    RecordWorld0Panic(const GbxCrashMinidump& dump, std::uint32_t faultCause,
                      std::uint32_t resetReason, std::uint8_t crashSlot) noexcept;

    [[nodiscard]] foundation::Expected<MinidumpWriteResult> HarvestPendingKernelPanic() noexcept;

    [[nodiscard]] static CrashBootMetaFields ExtractBootMetaFields(const GbxCrashMinidump& dump,
                                                                   std::uint32_t faultCause,
                                                                   std::uint32_t resetReason,
                                                                   std::uint8_t crashSlot) noexcept;

    [[nodiscard]] static bool VerifyPanicPacket(std::span<const std::uint8_t> rawBytes,
                                                PanicSlotPacket& outPacket) noexcept;

    [[nodiscard]] std::uint32_t NextWorld1Sequence() const noexcept { return m_world1Seq; }
    [[nodiscard]] std::uint32_t NextKernelSequence() const noexcept { return m_kernelSeq; }

private:
    [[nodiscard]] foundation::Status LoadPendingPanicPacket(PanicSlotPacket& outPacket,
                                                            bool& clearFlash) const noexcept;
    [[nodiscard]] static std::string_view FormatCrashPath(std::string_view prefix,
                                                          std::uint32_t slotOrSeq,
                                                          std::span<char> scratch) noexcept;

    MinidumpStorageHooks m_hooks{};
    std::uint32_t m_world1Seq{0U};
    std::uint32_t m_kernelSeq{0U};
};

} // namespace gbx::kernel::core
