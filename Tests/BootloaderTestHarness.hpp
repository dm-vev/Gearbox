/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   BootloaderTestHarness.hpp
 *
 * In-memory mock flash, clock, and platform harness for Stage-2 bootloader tests.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::test_harness
{

inline int g_failures = 0;

inline void CheckImpl(bool condition, const char* expr, int line) noexcept
{
    if (!condition)
    {
        (void)std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr); // NOLINT(cert-err33-c)
        ++g_failures;
    }
}

#define CHECK(cond) ::gbx::bootloader::test_harness::CheckImpl((cond), #cond, __LINE__)

// Sparse sector-backed 16 MB virtual flash kept in BSS so tests stay stack-light under ASan.
class VirtualFlashStorage final : public IBootFlashStorage
{
public:
    static constexpr usize kSectorBytes = 4096;
    static constexpr usize kMaxMappedSectors = 256;

    void Reset() noexcept
    {
        for (SectorSlot& slot : m_slots)
        {
            slot.used = false;
            slot.baseOffset = 0;
            slot.data.fill(0xFF);
        }
        m_eraseCount = 0;
        m_failNextErase = false;
        m_badWrite = false;
        m_failWrite = false;
    }
    void FailNextErase() noexcept { m_failNextErase = true; }
    void FailNextWrite() noexcept { m_failWrite = true; }
    void CorruptNextWrite() noexcept { m_badWrite = true; }
    [[nodiscard]] u32 EraseCount() const noexcept { return m_eraseCount; }

    void CorruptByte(u32 offset) noexcept
    {
        const u32 base = offset & ~(static_cast<u32>(kSectorBytes) - 1);
        if (SectorSlot* slot = AllocateSlot(base); slot != nullptr)
        {
            slot->data[offset - base] ^= 0x5A;
        }
    }

    u32 TotalBytes() const noexcept override { return kInternalFlashTotalBytes; }
    u32 SectorBytes() const noexcept override { return static_cast<u32>(kSectorBytes); }

    [[nodiscard]] Status Read(u32 offset, u8* dst, usize len) noexcept override
    {
        if (!dst || !IsRangeInPartition(kInternalFlashTotalBytes, offset, len))
        {
            return StatusCode::OutOfRange;
        }

        usize done = 0;
        while (done < len)
        {
            const u32 cur = offset + static_cast<u32>(done);
            const u32 base = cur & ~(static_cast<u32>(kSectorBytes) - 1);
            const usize inSector = cur - base;
            const usize remain = len - done;
            const usize avail = kSectorBytes - inSector;
            const usize take = (remain < avail) ? remain : avail;

            SectorSlot* slot = FindSlot(base);
            if (!slot)
            {
                std::memset(dst + done, 0xFF, take);
            }
            else
            {
                std::memcpy(dst + done, slot->data.data() + inSector, take);
            }
            done += take;
        }

        return Status::ok();
    }

    [[nodiscard]] Status EraseSector(u32 offset) noexcept override
    {
        if (m_failNextErase)
        {
            m_failNextErase = false;
            return StatusCode::InputOutputError;
        }
        if ((offset % kSectorBytes) != 0 || offset >= kInternalFlashTotalBytes)
        {
            return StatusCode::InvalidAlignment;
        }

        ++m_eraseCount;
        if (SectorSlot* slot = FindSlot(offset); slot != nullptr)
        {
            slot->data.fill(0xFF);
        }

        return Status::ok();
    }

    [[nodiscard]] Status Write(u32 offset, const u8* src, usize len) noexcept override
    {
        if (!src || !IsRangeInPartition(kInternalFlashTotalBytes, offset, len))
        {
            return StatusCode::OutOfRange;
        }

        if (m_failWrite)
        {
            m_failWrite = false;
            return StatusCode::InputOutputError;
        }
        usize done = 0;
        while (done < len)
        {
            const u32 cur = offset + static_cast<u32>(done);
            const u32 base = cur & ~(static_cast<u32>(kSectorBytes) - 1);
            const usize inSector = cur - base;
            const usize remain = len - done;
            const usize avail = kSectorBytes - inSector;
            const usize take = (remain < avail) ? remain : avail;

            SectorSlot* slot = AllocateSlot(base);
            if (!slot)
            {
                return StatusCode::OutOfMemory;
            }

            for (usize i = 0; i < take; ++i)
            {
                slot->data[inSector + i] &= src[done + i];
            }
            done += take;
        }

        if (m_badWrite)
        {
            m_badWrite = false;
            CorruptByte(offset);
        }
        return Status::ok();
    }

private:
    bool m_badWrite{false};
    bool m_failWrite{false};
    struct SectorSlot
    {
        bool used{false};
        u32 baseOffset{0};
        std::array<u8, kSectorBytes> data{};
    };

    SectorSlot* FindSlot(u32 base) noexcept
    {
        for (SectorSlot& slot : m_slots)
        {
            if (slot.used && slot.baseOffset == base)
            {
                return &slot;
            }
        }
        return nullptr;
    }

    SectorSlot* AllocateSlot(u32 base) noexcept
    {
        if (SectorSlot* existing = FindSlot(base); existing != nullptr)
        {
            return existing;
        }
        for (SectorSlot& slot : m_slots)
        {
            if (!slot.used)
            {
                slot.used = true;
                slot.baseOffset = base;
                slot.data.fill(0xFF);
                return &slot;
            }
        }
        return nullptr;
    }

    std::array<SectorSlot, kMaxMappedSectors> m_slots{};
    u32 m_eraseCount{0};
    bool m_failNextErase{false};
};

class LoopbackTransport final : public IBootTransport
{
public:
    static constexpr usize kCap = 32768;

    void Reset() noexcept
    {
        m_rxHead = 0;
        m_rxTail = 0;
        m_txLen = 0;
        m_txLog[0] = '\0';
        m_connected = true;
    }

    void PushRx(const void* data, usize len) noexcept
    {
        const auto* bytes = static_cast<const u8*>(data);
        for (usize i = 0; i < len && m_rxTail < kCap; ++i)
        {
            m_rx[m_rxTail++] = bytes[i];
        }
    }

    void PushCommand(const char* cmd) noexcept { PushRx(cmd, std::strlen(cmd)); }

    bool TxContains(const char* needle) const noexcept
    {
        return std::strstr(m_txLog, needle) != nullptr;
    }

    void ClearTx() noexcept
    {
        m_txLen = 0;
        m_txLog[0] = '\0';
    }

    usize AvailableBytes() noexcept override { return m_rxTail - m_rxHead; }

    usize Read(u8* dst, usize maxLen) noexcept override
    {
        const usize avail = AvailableBytes();
        const usize take = (avail < maxLen) ? avail : maxLen;
        if (take > 0)
        {
            std::memcpy(dst, m_rx.data() + m_rxHead, take);
            m_rxHead += take;
            if (m_rxHead == m_rxTail)
            {
                m_rxHead = 0;
                m_rxTail = 0;
            }
        }
        return take;
    }

    usize Write(const u8* src, usize len) noexcept override
    {
        if (m_txLen + len + 1 < sizeof(m_txLog))
        {
            std::memcpy(m_txLog + m_txLen, src, len);
            m_txLen += len;
            m_txLog[m_txLen++] = '\n';
            m_txLog[m_txLen] = '\0';
        }
        return len;
    }

    bool IsConnected() noexcept override { return m_connected; }
    u32 LinkSpeedMbps() const noexcept override { return 12; }

private:
    std::array<u8, kCap> m_rx{};
    usize m_rxHead{0};
    usize m_rxTail{0};
    char m_txLog[8192]{};
    usize m_txLen{0};
    bool m_connected{true};
};

struct FakeSecurityHardware final : public ISecurityHardware
{
    HardwareSecuritySnapshot snap{};

    HardwareSecuritySnapshot ReadSnapshot() const noexcept override { return snap; }
};

struct FakeSystemActions final : public IBootSystemActions
{
    u32 nowMs{1000};
    usize psramBytes{8 * 1024 * 1024};
    bool bootRamCalled{false};
    usize bootRamSize{0};

    void Reboot() noexcept override {}
    void PowerOff() noexcept override {}

    [[nodiscard]] Status BootFromRam(const u8*, usize size) noexcept override
    {
        bootRamCalled = true;
        bootRamSize = size;
        return Status::ok();
    }

    void LogLine(std::string_view) noexcept override {}
    u32 MonotonicMs() const noexcept override { return nowMs; }
    usize AvailablePsramBytes() const noexcept override { return psramBytes; }
    std::string_view DeviceSerial() const noexcept override { return "GBX-F09E9E00AD18"; }
};

inline bool DummyEd25519Verify(const u8 pubkey[32], const u8* msg, usize len,
                               const u8 sig[64]) noexcept
{
    if (len != 32)
    {
        return false;
    }

    for (usize i = 0; i < 32; ++i)
    {
        if (sig[i] != static_cast<u8>(msg[i] ^ pubkey[i]))
        {
            return false;
        }
    }

    return true;
}

} // namespace gbx::bootloader::test_harness
