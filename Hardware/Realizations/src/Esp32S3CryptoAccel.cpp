/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3CryptoAccel.cpp
 *
 * Hardware MMIO driver (ESP32-S3) and deterministic software fallback (host)
 * for TRNG, SHA-256, and AES-256 block encryption. Bounded polling; zero heap.
 */

#include "gbx/Hardware/Realizations/Esp32S3CryptoAccel.hpp"

#include <cstring>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::hardware::realizations
{
namespace
{

using detail::AddRoundKey;
using detail::ApplySubShiftRows;
using detail::kAesRcon;
using detail::kSha256RoundConstants;
using detail::MixColumns;
using detail::RotR32;
using detail::SubWord;
using foundation::read_big_endian_u32;
using foundation::write_big_endian_u32;
using foundation::write_big_endian_u64;
#if defined(GEARBOX_TARGET_ESP32S3)
using foundation::read_little_endian_u32;
using foundation::write_little_endian_u32;
#endif

#if !defined(GEARBOX_TARGET_ESP32S3)
void ExpandAes256Key(std::span<const std::uint8_t, 32> key,
                     std::array<std::uint32_t, 60>& rk) noexcept
{
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        rk[i] = read_big_endian_u32(key.data() + (i * 4U));
    }
    for (std::size_t i = 8U; i < 60U; ++i)
    {
        std::uint32_t t = rk[i - 1U];
        if ((i % 8U) == 0U)
        {
            const std::uint32_t rcon = static_cast<std::uint32_t>(kAesRcon[i / 8U]) << 24U;
            t = SubWord((t << 8U) | (t >> 24U)) ^ rcon;
        }
        else if ((i % 8U) == 4U)
        {
            t = SubWord(t);
        }
        rk[i] = rk[i - 8U] ^ t;
    }
}

void SoftwareSha256Compress(Sha256BlockState& st, std::span<const std::uint8_t, 64> blk) noexcept
{
    std::array<std::uint32_t, 64> w{};
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        w[i] = read_big_endian_u32(blk.data() + (i * 4U));
    }
    for (std::size_t i = 16U; i < 64U; ++i)
    {
        const std::uint32_t s0 =
            RotR32(w[i - 15U], 7U) ^ RotR32(w[i - 15U], 18U) ^ (w[i - 15U] >> 3U);
        const std::uint32_t s1 =
            RotR32(w[i - 2U], 17U) ^ RotR32(w[i - 2U], 19U) ^ (w[i - 2U] >> 10U);
        w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
    }
    std::array<std::uint32_t, 8> v = st.words;
    for (std::size_t i = 0U; i < 64U; ++i)
    {
        const std::uint32_t s1 = RotR32(v[4], 6U) ^ RotR32(v[4], 11U) ^ RotR32(v[4], 25U);
        const std::uint32_t ch = (v[4] & v[5]) ^ ((~v[4]) & v[6]);
        const std::uint32_t t1 = v[7] + s1 + ch + kSha256RoundConstants[i] + w[i];
        const std::uint32_t s0 = RotR32(v[0], 2U) ^ RotR32(v[0], 13U) ^ RotR32(v[0], 22U);
        const std::uint32_t maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        v = {t1 + s0 + maj, v[0], v[1], v[2], v[3] + t1, v[4], v[5], v[6]};
    }
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        st.words[i] += v[i];
    }
    st.started = true;
}
#endif

#if defined(GEARBOX_TARGET_ESP32S3)
[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}
inline void MmioWrite(std::uint32_t addr, std::uint32_t val) noexcept
{
    *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr)) = val;
}
[[nodiscard]] bool PollZero(std::uint32_t addr, std::uint32_t limit) noexcept
{
    for (std::uint32_t i = 0U; i < limit; ++i)
    {
        if (MmioRead(addr) == 0U)
        {
            return true;
        }
    }
    return false;
}
#endif

} // namespace

Esp32S3CryptoAccel::Esp32S3CryptoAccel(std::uint32_t pollLimit) noexcept
    : m_pollLimit(pollLimit == 0U ? Esp32S3CryptoRegs::kDefaultPollLimit : pollLimit)
{
}

foundation::Status Esp32S3CryptoAccel::Initialize() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    constexpr std::uint32_t kRtcCntlClkConfReg = 0x60008074U;
    constexpr std::uint32_t kRtcCntlDigClk8mEn = 1U << 10U;
    constexpr std::uint32_t kApbCtrlWifiClkEnReg = 0x60026014U;
    constexpr std::uint32_t kSystemWifiClkRngEn = 1U << 15U;
    constexpr std::uint32_t kSystemPeripClkEn0Reg = 0x600C0018U;
    constexpr std::uint32_t kSystemPeripRstEn0Reg = 0x600C0020U;
    constexpr std::uint32_t kSystemApbSaradcClkEn = 1U << 28U;
    constexpr std::uint32_t kApbSaradcCtrlReg = 0x60040000U;
    constexpr std::uint32_t kApbSaradcSarClkGated = 1U << 6U;
    constexpr std::uint32_t kApbSaradcXpdSarForceOn = 0x3U << 27U;

    const std::uint32_t bits = Esp32S3CryptoRegs::kAesClkRstBit | Esp32S3CryptoRegs::kShaClkRstBit;
    MmioWrite(Esp32S3CryptoRegs::kSystemPeripClkEn1Reg,
              MmioRead(Esp32S3CryptoRegs::kSystemPeripClkEn1Reg) | bits);
    MmioWrite(Esp32S3CryptoRegs::kSystemPeripRstEn1Reg,
              MmioRead(Esp32S3CryptoRegs::kSystemPeripRstEn1Reg) & ~bits);
    MmioWrite(Esp32S3CryptoRegs::kAesDmaEnableReg, 0U);
    // Enable RC_FAST (8 MHz), RNG clock, and SARADC entropy sources per ESP32-S3 TRM §25.3
    // so pre-Wi-Fi WDEV_RND_REG reads yield hardware noise rather than LFSR output.
    MmioWrite(kRtcCntlClkConfReg, MmioRead(kRtcCntlClkConfReg) | kRtcCntlDigClk8mEn);
    MmioWrite(kApbCtrlWifiClkEnReg, MmioRead(kApbCtrlWifiClkEnReg) | kSystemWifiClkRngEn);
    MmioWrite(kSystemPeripClkEn0Reg, MmioRead(kSystemPeripClkEn0Reg) | kSystemApbSaradcClkEn);
    MmioWrite(kSystemPeripRstEn0Reg, MmioRead(kSystemPeripRstEn0Reg) & ~kSystemApbSaradcClkEn);
    MmioWrite(kApbSaradcCtrlReg,
              MmioRead(kApbSaradcCtrlReg) | kApbSaradcSarClkGated | kApbSaradcXpdSarForceOn);
    for (std::uint32_t i = 0U; i < Esp32S3CryptoRegs::kTrngWarmupReads; ++i)
    {
        m_lastTrngWord = MmioRead(Esp32S3CryptoRegs::kWdevRndReg);
    }
#endif
    m_identicalStreak = 0U;
    m_initialized = true;
    return foundation::StatusCode::Ok;
}

foundation::Expected<std::uint32_t> Esp32S3CryptoAccel::ReadTrngWord() noexcept
{
    if (!m_initialized)
    {
        return foundation::Status{foundation::StatusCode::InvalidState};
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    const std::uint32_t word = MmioRead(Esp32S3CryptoRegs::kWdevRndReg);
    if (word == m_lastTrngWord && ++m_identicalStreak >= Esp32S3CryptoRegs::kMaxIdenticalTrngReads)
    {
        return foundation::Status{foundation::StatusCode::HardwareFault};
    }
    if (word != m_lastTrngWord)
    {
        m_identicalStreak = 0U;
        m_lastTrngWord = word;
    }
    return word;
#else
    std::uint32_t x = m_prngState;
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    m_prngState = x;
    m_lastTrngWord = x;
    return x;
#endif
}

foundation::Status Esp32S3CryptoAccel::FillRandomBytes(std::span<std::uint8_t> destination) noexcept
{
    for (std::size_t off = 0U; off < destination.size();)
    {
        const auto w = ReadTrngWord();
        if (!w.has_value())
        {
            return w.error();
        }
        for (std::size_t b = 0U; b < 4U && off < destination.size(); ++b)
        {
            destination[off++] = static_cast<std::uint8_t>((w.value() >> (b * 8U)) & 0xFFU);
        }
    }
    return foundation::StatusCode::Ok;
}

foundation::Status
Esp32S3CryptoAccel::Sha256Block(Sha256BlockState& state,
                                std::span<const std::uint8_t, kSha256BlockBytes> block) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    MmioWrite(Esp32S3CryptoRegs::kShaModeReg, Esp32S3CryptoRegs::kShaModeSha256);
    MmioWrite(Esp32S3CryptoRegs::kShaDmaBlockNumReg, 0U);
    for (std::size_t i = 0U; i < 16U; ++i)
    {
        MmioWrite(Esp32S3CryptoRegs::kShaMMemBase + static_cast<std::uint32_t>(i * 4U),
                  read_little_endian_u32(block.data() + (i * 4U)));
    }
    const std::uint32_t trigger =
        state.started ? Esp32S3CryptoRegs::kShaContinueReg : Esp32S3CryptoRegs::kShaStartReg;
    MmioWrite(trigger, 1U);
    if (!PollZero(Esp32S3CryptoRegs::kShaBusyReg, m_pollLimit))
    {
        return foundation::StatusCode::TimedOut;
    }
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        const std::uint32_t raw =
            MmioRead(Esp32S3CryptoRegs::kShaHMemBase + static_cast<std::uint32_t>(i * 4U));
        state.words[i] = ((raw & 0xFFU) << 24U) | ((raw & 0xFF00U) << 8U) |
                         ((raw >> 8U) & 0xFF00U) | ((raw >> 24U) & 0xFFU);
    }
    state.started = true;
    return foundation::StatusCode::Ok;
#else
    SoftwareSha256Compress(state, block);
    return foundation::StatusCode::Ok;
#endif
}

foundation::Status
Esp32S3CryptoAccel::Sha256Digest(std::span<const std::uint8_t> message,
                                 std::span<std::uint8_t, kSha256DigestBytes> outDigest) noexcept
{
    Sha256BlockState state{};
    std::size_t off = 0U;
    while ((message.size() - off) >= kSha256BlockBytes)
    {
        if (const auto s =
                Sha256Block(state, std::span<const std::uint8_t, 64>{message.data() + off, 64U});
            !s.is_ok())
        {
            return s;
        }
        off += kSha256BlockBytes;
    }
    std::array<std::uint8_t, kSha256BlockBytes> tail{};
    const std::size_t rem = message.size() - off;
    if (rem > 0U)
    {
        std::memcpy(tail.data(), message.data() + off, rem);
    }
    tail[rem] = 0x80U;
    if (rem >= 56U)
    {
        if (const auto s = Sha256Block(state, std::span<const std::uint8_t, 64>{tail}); !s.is_ok())
        {
            return s;
        }
        tail.fill(0U);
    }
    write_big_endian_u64(tail.data() + 56U, static_cast<std::uint64_t>(message.size()) * 8ULL);
    if (const auto s = Sha256Block(state, std::span<const std::uint8_t, 64>{tail}); !s.is_ok())
    {
        return s;
    }
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        write_big_endian_u32(outDigest.data() + (i * 4U), state.words[i]);
    }
    return foundation::StatusCode::Ok;
}

foundation::Status Esp32S3CryptoAccel::Aes256EncryptBlock(
    std::span<const std::uint8_t, kAes256KeyBytes> key,
    std::span<const std::uint8_t, kAesBlockBytes> plaintext,
    std::span<std::uint8_t, kAesBlockBytes> outCiphertext) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    MmioWrite(Esp32S3CryptoRegs::kAesDmaEnableReg, 0U);
    MmioWrite(Esp32S3CryptoRegs::kAesModeReg, Esp32S3CryptoRegs::kAesMode256Encrypt);
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        MmioWrite(Esp32S3CryptoRegs::kAesKeyBase + static_cast<std::uint32_t>(i * 4U),
                  read_little_endian_u32(key.data() + (i * 4U)));
    }
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        MmioWrite(Esp32S3CryptoRegs::kAesTextInBase + static_cast<std::uint32_t>(i * 4U),
                  read_little_endian_u32(plaintext.data() + (i * 4U)));
    }
    MmioWrite(Esp32S3CryptoRegs::kAesTriggerReg, 1U);
    if (!PollZero(Esp32S3CryptoRegs::kAesStateReg, m_pollLimit))
    {
        return foundation::StatusCode::TimedOut;
    }
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        write_little_endian_u32(
            outCiphertext.data() + (i * 4U),
            MmioRead(Esp32S3CryptoRegs::kAesTextOutBase + static_cast<std::uint32_t>(i * 4U)));
    }
    return foundation::StatusCode::Ok;
#else
    std::array<std::uint32_t, 60> rk{};
    ExpandAes256Key(key, rk);
    std::array<std::uint8_t, 16> st{};
    std::memcpy(st.data(), plaintext.data(), 16U);
    AddRoundKey(st, rk, 0U);
    for (std::size_t r = 1U; r < 14U; ++r)
    {
        ApplySubShiftRows(st);
        MixColumns(st);
        AddRoundKey(st, rk, r);
    }
    ApplySubShiftRows(st);
    AddRoundKey(st, rk, 14U);
    std::memcpy(outCiphertext.data(), st.data(), 16U);
    return foundation::StatusCode::Ok;
#endif
}

} // namespace gbx::hardware::realizations
