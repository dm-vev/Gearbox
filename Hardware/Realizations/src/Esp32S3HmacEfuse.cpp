/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3HmacEfuse.cpp
 *
 * Implementation of ESP32-S3 hardware HMAC peripheral (`0x6003E000`) upstream
 * HMAC-SHA-256 computation and domain-separated device-bound key derivation.
 */

#include "gbx/Hardware/Realizations/Esp32S3HmacEfuse.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"

namespace gbx::hardware::realizations
{
namespace
{

void VolatileZero(void* ptr, std::size_t len) noexcept
{
    auto* bytes = static_cast<volatile std::uint8_t*>(ptr);
    for (std::size_t i = 0U; i < len; ++i)
    {
        bytes[i] = 0U;
    }
}

#if defined(GEARBOX_TARGET_ESP32S3)
[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}
inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}
[[nodiscard]] bool WaitNotBusy(std::uint32_t limit) noexcept
{
    for (std::uint32_t i = 0U; i < limit; ++i)
    {
        if (MmioRead(Esp32S3HmacRegs::kQueryBusyReg) == 0U)
        {
            return true;
        }
    }
    return false;
}
void WriteMessageBlock(const std::uint8_t* block) noexcept
{
    for (std::size_t w = 0U; w < 16U; ++w)
    {
        MmioWrite(Esp32S3HmacRegs::kWrMessageMem + static_cast<std::uint32_t>(w * 4U),
                  foundation::read_little_endian_u32(block + (w * 4U)));
    }
}
[[nodiscard]] foundation::Status FeedPaddedMessage(std::span<const std::uint8_t> message,
                                                   std::uint32_t pollLimit) noexcept
{
    std::size_t off = 0U;
    const std::uint64_t totalBits = (static_cast<std::uint64_t>(message.size()) + 64ULL) * 8ULL;
    while (message.size() - off >= Esp32S3HmacEfuse::kBlockBytes)
    {
        WriteMessageBlock(message.data() + off);
        off += Esp32S3HmacEfuse::kBlockBytes;
        const bool last = (off == message.size());
        MmioWrite(last ? Esp32S3HmacRegs::kSetMessageOneReg : Esp32S3HmacRegs::kSetMessageIngReg,
                  1U);
        if (!WaitNotBusy(pollLimit))
        {
            return foundation::StatusCode::TimedOut;
        }
        if (last)
        {
            std::array<std::uint8_t, Esp32S3HmacEfuse::kBlockBytes> pad{};
            pad[0] = 0x80U;
            foundation::write_big_endian_u64(pad.data() + 56U, totalBits);
            WriteMessageBlock(pad.data());
            MmioWrite(Esp32S3HmacRegs::kSetMessagePadReg, 1U);
            return WaitNotBusy(pollLimit) ? foundation::Status::ok()
                                          : foundation::Status{foundation::StatusCode::TimedOut};
        }
    }
    std::array<std::uint8_t, Esp32S3HmacEfuse::kBlockBytes> tail{};
    const std::size_t rem = message.size() - off;
    if (rem > 0U)
    {
        std::memcpy(tail.data(), message.data() + off, rem);
    }
    tail[rem] = 0x80U;
    if (rem > 55U)
    {
        WriteMessageBlock(tail.data());
        MmioWrite(Esp32S3HmacRegs::kSetMessageIngReg, 1U);
        if (!WaitNotBusy(pollLimit))
        {
            return foundation::StatusCode::TimedOut;
        }
        tail.fill(0U);
    }
    foundation::write_big_endian_u64(tail.data() + 56U, totalBits);
    WriteMessageBlock(tail.data());
    MmioWrite(Esp32S3HmacRegs::kSetMessageEndReg, 1U);
    return WaitNotBusy(pollLimit) ? foundation::Status::ok()
                                  : foundation::Status{foundation::StatusCode::TimedOut};
}
#else
[[nodiscard]] foundation::Status
ComputeHostHmacSha256(std::span<const std::uint8_t, Esp32S3HmacEfuse::kKeyBytes> key,
                      std::span<const std::uint8_t> message,
                      std::span<std::uint8_t, Esp32S3HmacEfuse::kDigestBytes> outDigest) noexcept
{
    constexpr std::size_t kBlk = Esp32S3HmacEfuse::kBlockBytes;
    constexpr std::size_t kDig = Esp32S3HmacEfuse::kDigestBytes;
    std::array<std::uint8_t, kBlk> ipad{};
    std::array<std::uint8_t, kBlk> opad{};
    for (std::size_t i = 0U; i < kBlk; ++i)
    {
        const std::uint8_t kb = (i < kDig) ? key[i] : 0U;
        ipad[i] = static_cast<std::uint8_t>(kb ^ 0x36U);
        opad[i] = static_cast<std::uint8_t>(kb ^ 0x5CU);
    }
    Esp32S3CryptoAccel sha{};
    foundation::Status st = sha.Initialize();
    Sha256BlockState state{};
    if (st.is_ok())
    {
        st = sha.Sha256Block(state, ipad);
    }
    std::size_t off = 0U;
    while (st.is_ok() && (message.size() - off) >= kBlk)
    {
        std::array<std::uint8_t, kBlk> blk{};
        std::memcpy(blk.data(), message.data() + off, kBlk);
        st = sha.Sha256Block(state, blk);
        off += kBlk;
    }
    if (st.is_ok())
    {
        std::array<std::uint8_t, kBlk> tail{};
        const std::size_t rem = message.size() - off;
        if (rem > 0U)
        {
            std::memcpy(tail.data(), message.data() + off, rem);
        }
        tail[rem] = 0x80U;
        if (rem > 55U)
        {
            st = sha.Sha256Block(state, tail);
            tail.fill(0U);
        }
        if (st.is_ok())
        {
            foundation::write_big_endian_u64(
                tail.data() + 56U, (static_cast<std::uint64_t>(message.size()) + kBlk) * 8ULL);
            st = sha.Sha256Block(state, tail);
        }
    }
    std::array<std::uint8_t, kBlk + kDig> outerMsg{};
    if (st.is_ok())
    {
        std::memcpy(outerMsg.data(), opad.data(), kBlk);
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            foundation::write_big_endian_u32(outerMsg.data() + kBlk + (i * 4U), state.words[i]);
        }
        st = sha.Sha256Digest(outerMsg, outDigest);
    }
    VolatileZero(ipad.data(), ipad.size());
    VolatileZero(opad.data(), opad.size());
    VolatileZero(outerMsg.data(), outerMsg.size());
    return st;
}
#endif

} // namespace

Esp32S3HmacEfuse::Esp32S3HmacEfuse(std::uint32_t pollLimit) noexcept
    : m_pollLimit(pollLimit == 0U ? Esp32S3HmacRegs::kDefaultPollLimit : pollLimit)
{
}

foundation::Status Esp32S3HmacEfuse::Initialize() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    const std::uint32_t bits = Esp32S3HmacRegs::kShaClkRstBit | Esp32S3HmacRegs::kHmacClkRstBit;
    MmioWrite(Esp32S3HmacRegs::kSystemPeripClkEn1Reg,
              MmioRead(Esp32S3HmacRegs::kSystemPeripClkEn1Reg) | bits);
    MmioWrite(Esp32S3HmacRegs::kSystemPeripRstEn1Reg,
              MmioRead(Esp32S3HmacRegs::kSystemPeripRstEn1Reg) & ~bits);
#endif
    m_initialized = true;
    return foundation::Status::ok();
}

std::uint8_t Esp32S3HmacEfuse::ReadKeyPurpose(std::uint8_t slot) const noexcept
{
    if (slot >= kKeySlotCount)
    {
        return 0U;
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    const std::uint32_t d1 = MmioRead(Esp32S3HmacRegs::kEfuseRdRepeatData1Reg);
    const std::uint32_t d2 = MmioRead(Esp32S3HmacRegs::kEfuseRdRepeatData2Reg);
    const std::array<std::uint32_t, 6U> p{(d1 >> 24U) & 0x0FU, (d1 >> 28U) & 0x0FU,
                                          (d2 >> 0U) & 0x0FU,  (d2 >> 4U) & 0x0FU,
                                          (d2 >> 8U) & 0x0FU,  (d2 >> 12U) & 0x0FU};
    return static_cast<std::uint8_t>(p[slot]);
#else
    return m_hostPurposes[slot];
#endif
}

foundation::Expected<std::uint8_t> Esp32S3HmacEfuse::FindUpstreamKeySlot() const noexcept
{
    for (std::uint8_t slot = 0U; slot < kKeySlotCount; ++slot)
    {
        if (ReadKeyPurpose(slot) == Esp32S3HmacRegs::kEfuseKeyPurposeHmacUp)
        {
            return slot;
        }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::KeyNotFound});
}

bool Esp32S3HmacEfuse::IsKeySlotReady(std::uint8_t slot) const noexcept
{
    return slot < kKeySlotCount && ReadKeyPurpose(slot) == Esp32S3HmacRegs::kEfuseKeyPurposeHmacUp;
}

foundation::Status
Esp32S3HmacEfuse::ComputeUpstreamHmac(std::uint8_t slot, std::span<const std::uint8_t> message,
                                      std::span<std::uint8_t, kDigestBytes> outDigest) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (!IsKeySlotReady(slot))
    {
        VolatileZero(outDigest.data(), outDigest.size());
        return foundation::StatusCode::KeyNotFound;
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    MmioWrite(Esp32S3HmacRegs::kSetStartReg, 1U);
    MmioWrite(Esp32S3HmacRegs::kSetParaPurposeReg, Esp32S3HmacRegs::kEfuseKeyPurposeHmacUp);
    MmioWrite(Esp32S3HmacRegs::kSetParaKeyReg, static_cast<std::uint32_t>(slot));
    MmioWrite(Esp32S3HmacRegs::kSetParaFinishReg, 1U);
    if (!WaitNotBusy(m_pollLimit) || MmioRead(Esp32S3HmacRegs::kQueryErrorReg) != 0U)
    {
        const bool busyFail = MmioRead(Esp32S3HmacRegs::kQueryBusyReg) != 0U;
        MmioWrite(Esp32S3HmacRegs::kSetResultFinishReg, 1U);
        return busyFail ? foundation::StatusCode::TimedOut : foundation::StatusCode::HardwareFault;
    }
    const foundation::Status st = FeedPaddedMessage(message, m_pollLimit);
    if (st.is_ok())
    {
        for (std::size_t w = 0U; w < 8U; ++w)
        {
            foundation::write_little_endian_u32(
                outDigest.data() + (w * 4U),
                MmioRead(Esp32S3HmacRegs::kRdResultMem + static_cast<std::uint32_t>(w * 4U)));
        }
    }
    MmioWrite(Esp32S3HmacRegs::kSetResultFinishReg, 1U);
    return st;
#else
    return ComputeHostHmacSha256(m_hostKeys[slot], message, outDigest);
#endif
}

foundation::Status
Esp32S3HmacEfuse::DeriveDeviceBoundKey(std::uint8_t slot, std::string_view domainLabel,
                                       std::span<const std::uint8_t> salt,
                                       std::span<std::uint8_t, kDigestBytes> outKey) noexcept
{
    if (domainLabel.empty() || domainLabel.size() > kMaxDomainBytes || salt.size() > kMaxSaltBytes)
    {
        VolatileZero(outKey.data(), outKey.size());
        return foundation::StatusCode::InvalidArgument;
    }
    std::array<std::uint8_t, kDerivationPrefix.size() + 2U + kMaxDomainBytes + kMaxSaltBytes> buf{};
    std::size_t pos = 0U;
    std::memcpy(buf.data(), kDerivationPrefix.data(), kDerivationPrefix.size());
    pos += kDerivationPrefix.size();
    buf[pos++] = 0x00U;
    std::memcpy(buf.data() + pos, domainLabel.data(), domainLabel.size());
    pos += domainLabel.size();
    buf[pos++] = 0x00U;
    if (!salt.empty())
    {
        std::memcpy(buf.data() + pos, salt.data(), salt.size());
        pos += salt.size();
    }
    const foundation::Status st = ComputeUpstreamHmac(slot, {buf.data(), pos}, outKey);
    VolatileZero(buf.data(), pos);
    return st;
}

#if !defined(GEARBOX_TARGET_ESP32S3)
foundation::Status Esp32S3HmacEfuse::SetHostSlotKey(std::uint8_t slot,
                                                    std::span<const std::uint8_t, kKeyBytes> key,
                                                    std::uint8_t purpose) noexcept
{
    if (slot >= kKeySlotCount)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    std::memcpy(m_hostKeys[slot].data(), key.data(), kKeyBytes);
    m_hostPurposes[slot] = purpose;
    return foundation::Status::ok();
}

void Esp32S3HmacEfuse::ClearHostSlotKeys() noexcept
{
    VolatileZero(m_hostKeys.data(), sizeof(m_hostKeys));
    m_hostPurposes.fill(0U);
}
#endif

} // namespace gbx::hardware::realizations
