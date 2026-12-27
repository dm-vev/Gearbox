/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   NesVm.cpp
 *
 * Implements MOS 6502 instruction groups, indirect-JMP page-wrap quirk,
 * nametable/attribute RGB565 rendering, and CRC-sealed checkpoints.
 */

#include "gbx/Applications/Emulators/NesVm.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::apps::emulators
{
namespace
{
using namespace gbx::foundation;
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
constexpr std::array<u16, 64U> kNesPal{{
    0x630C, 0x0011, 0x0015, 0x3012, 0x580E, 0x6004, 0x5840, 0x4100, 0x29A0, 0x0220, 0x0260,
    0x0244, 0x01CC, 0x0000, 0x0000, 0x0000, 0xAD55, 0x027D, 0x21DF, 0x68FC, 0xA0B7, 0xA869,
    0x9980, 0x7AA0, 0x5380, 0x0C40, 0x0CA0, 0x0C68, 0x03B1, 0x0000, 0x0000, 0x0000, 0xFFFF,
    0x35BF, 0x64BF, 0xA3BF, 0xE33F, 0xFB13, 0xFBC7, 0xFD02, 0xDDE0, 0x8700, 0x4F27, 0x4F73,
    0x0F5B, 0x52AA, 0x0000, 0x0000, 0xFFFF, 0xA6DF, 0xBEBF, 0xD5DF, 0xF5BF, 0xFDBF, 0xFDDD,
    0xFEBA, 0xFF36, 0xE7B6, 0xC7B9, 0xBFBD, 0xB7BF, 0xB5B6, 0x0000, 0x0000,
}};
constexpr std::size_t kFixedBytes = NesVm::kRamBytes + NesVm::kPrgRomBytes + NesVm::kChrRomBytes +
                                    NesVm::kNametableBytes + NesVm::kPaletteBytes;
struct NesCkptHdr
{
    u32 prgSize{0U}, steps{0U};
    u16 pc{0U}, ppuAddr{0U};
    u8 a{0U}, x{0U}, y{0U}, sp{0U}, p{0U}, ppuCtrl{0U}, ppuBuf{0U}, j1{0U}, j1s{0U}, fl{0U}, p0{0U},
        p1{0U};
};
} // namespace

void NesVm::ExecAdc(u8 rhs) noexcept
{
    const auto sum = static_cast<u16>(m_a + rhs + ((m_p & kFlagC) != 0U ? 1U : 0U));
    const auto res = static_cast<u8>(sum);
    SetFlag(kFlagC, sum > 0xFFU), SetFlag(kFlagV, ((~(m_a ^ rhs)) & (m_a ^ res) & 0x80U) != 0U);
    UpdateZn(m_a = res);
}

void NesVm::ExecCmp(u8 lhs, u8 rhs) noexcept
{
    SetFlag(kFlagC, lhs >= rhs);
    UpdateZn(static_cast<u8>(lhs - rhs));
}

Status NesVm::ExecGroup1(u8 op) noexcept
{
    const auto m = static_cast<u8>((op >> 2U) & 7U);
    const u16 addr = (m == 0U)              ? ReadZpWord(static_cast<u8>(FetchByte() + m_x))
                     : (m == 1U || m == 5U) ? static_cast<u8>(FetchByte() + (m == 5U ? m_x : 0U))
                     : (m == 2U)            ? m_pc++
                     : (m == 4U)
                         ? static_cast<u16>(ReadZpWord(FetchByte()) + m_y)
                         : static_cast<u16>(FetchWord() + (m == 6U ? m_y : (m == 7U ? m_x : 0U)));
    const auto alu = static_cast<u8>(op >> 5U);
    if (alu == 4U)
    {
        WriteByte(addr, m_a);
        return Status::ok();
    }
    const u8 v = ReadByte(addr);
    if (alu == 3U || alu == 7U)
    {
        ExecAdc(alu == 7U ? static_cast<u8>(~v) : v);
    }
    else if (alu == 6U)
    {
        ExecCmp(m_a, v);
    }
    else
    {
        UpdateZn(
            m_a = static_cast<u8>(
                alu == 0U ? (m_a | v) : (alu == 1U ? (m_a & v) : (alu == 2U ? (m_a ^ v) : v))));
    }
    return Status::ok();
}

Status NesVm::ExecAluXy(u8 op) noexcept
{
    const auto lo = static_cast<u8>(op & 0x0CU), hi = static_cast<u8>(op >> 4U);
    if (op == 0xE6U || op == 0xEEU || op == 0xC6U || op == 0xCEU)
    {
        const u16 a = (op & 8U) != 0U ? FetchWord() : FetchByte();
        const auto v = static_cast<u8>(ReadByte(a) + ((op & 0x20U) != 0U ? 1U : -1U));
        WriteByte(a, v);
        UpdateZn(v);
        return Status::ok();
    }
    if ((op & 0xDFU) == 0x84U || (op & 0xDFU) == 0x8CU)
    {
        WriteByte((op & 8U) != 0U ? FetchWord() : FetchByte(), (op & 2U) != 0U ? m_x : m_y);
        return Status::ok();
    }
    if (op == 0xA0U || op == 0xA4U || op == 0xACU || op == 0xA2U || op == 0xA6U || op == 0xAEU ||
        op == 0xC0U || op == 0xC4U || op == 0xCCU || op == 0xE0U || op == 0xE4U || op == 0xECU)
    {
        const u8 v = (lo == 0U) ? FetchByte() : ReadByte((lo == 4U) ? FetchByte() : FetchWord());
        if (hi == 0x0AU)
        {
            UpdateZn(((op & 2U) != 0U ? m_x : m_y) = v);
        }
        else
        {
            ExecCmp(hi == 0x0EU ? m_x : m_y, v);
        }
        return Status::ok();
    }
    return StatusCode::NotSupported;
}

Status NesVm::ExecFlow(u8 op) noexcept
{
    if ((op & 0x1FU) == 0x10U)
    {
        static constexpr std::array<u8, 4U> kM{{kFlagN, kFlagV, kFlagC, kFlagZ}};
        const auto off = static_cast<std::int8_t>(FetchByte());
        const bool tk = ((m_p & kM[op >> 6U]) != 0U) == ((op & 0x20U) != 0U);
        m_pc = tk ? static_cast<u16>(static_cast<std::int32_t>(m_pc) + off) : m_pc;
        return Status::ok();
    }
    if (op == 0x20U)
    {
        const u16 d = FetchWord(), r = static_cast<u16>(m_pc - 1U);
        PushByte(static_cast<u8>(r >> 8U)), PushByte(static_cast<u8>(r));
        m_pc = d;
        return Status::ok();
    }
    if (op == 0x60U)
    {
        const u16 l = PopByte();
        m_pc = static_cast<u16>((l | (static_cast<u16>(PopByte()) << 8U)) + 1U);
        return Status::ok();
    }
    const u16 p = FetchWord();
    // Emulate the classic 6502 indirect JMP bug: high byte wraps within the same 256-byte page.
    const auto hi = static_cast<u16>((p & 0xFF00U) | ((p + 1U) & 0xFFU));
    m_pc =
        (op == 0x4CU) ? p : static_cast<u16>(ReadByte(p) | (static_cast<u16>(ReadByte(hi)) << 8U));
    return Status::ok();
}

Status NesVm::ExecMisc(u8 op) noexcept
{
    if ((op & 0x1FU) == 0x10U || op == 0x20U || op == 0x60U || op == 0x4CU || op == 0x6CU)
    {
        return ExecFlow(op);
    }
    if (op == 0x00U || op == 0xEAU)
    {
        m_p |= (op == 0x00U) ? kFlagB : 0U, m_halted = (op == 0x00U) ? true : m_halted;
        return Status::ok();
    }
    if (op == 0x18U || op == 0x38U || op == 0x58U || op == 0x78U || op == 0xB8U || op == 0xD8U ||
        op == 0xF8U)
    {
        SetFlag(op < 0x40U ? kFlagC : (op < 0x80U ? kFlagI : (op == 0xB8U ? kFlagV : kFlagD)),
                (op & 0x20U) != 0U);
        return Status::ok();
    }
    if (op == 0x48U || op == 0x08U || op == 0x68U || op == 0x28U)
    {
        if ((op & 0x20U) == 0U)
        {
            PushByte(op == 0x48U ? m_a : static_cast<u8>(m_p | kFlagB | kFlagU));
        }
        else if (op == 0x68U)
        {
            UpdateZn(m_a = PopByte());
        }
        else
        {
            m_p = static_cast<u8>((PopByte() & static_cast<u8>(~kFlagB)) | kFlagU);
        }
        return Status::ok();
    }
    if (op == 0xAAU || op == 0x8AU || op == 0xA8U || op == 0x98U || op == 0xBAU || op == 0x9AU ||
        op == 0xE8U || op == 0xC8U || op == 0xCAU || op == 0x88U)
    {
        if (op == 0x9AU)
        {
            m_sp = m_x;
            return Status::ok();
        }
        const u8 v = (op == 0xAAU)   ? (m_x = m_a)
                     : (op == 0x8AU) ? (m_a = m_x)
                     : (op == 0xA8U) ? (m_y = m_a)
                     : (op == 0x98U) ? (m_a = m_y)
                     : (op == 0xBAU) ? (m_x = m_sp)
                     : (op == 0xE8U) ? ++m_x
                     : (op == 0xC8U) ? ++m_y
                                     : ((op == 0xCAU) ? --m_x : --m_y);
        UpdateZn(v);
        return Status::ok();
    }
    return ExecAluXy(op);
}

Status NesVm::StepInstruction() noexcept
{
    if (!m_romLoaded || m_halted)
    {
        return m_romLoaded ? Status::ok() : StatusCode::InvalidState;
    }
    const u8 op = FetchByte();
    ++m_steps;
    return ((op & 3U) == 1U) ? ExecGroup1(op) : ExecMisc(op);
}

u16 NesVm::SamplePixel(u16 x, u16 y) const noexcept
{
    const std::size_t c = x / 8U, r = y / 8U;
    const std::size_t b = ((m_ppuCtrl & 0x10U) != 0U ? 0x1000U : 0U) +
                          static_cast<std::size_t>(m_nametable[r * 32U + c]) * 16U;
    const auto sh = static_cast<u8>(7U - (x & 7U));
    const auto p0 = static_cast<u16>(b + (y & 7U)), p1 = static_cast<u16>(p0 + 8U);
    const u8 lo = (m_bankedCart != nullptr) ? m_bankedCart->ReadChr(p0) : m_chrRom[p0];
    const u8 hi = (m_bankedCart != nullptr) ? m_bankedCart->ReadChr(p1) : m_chrRom[p1];
    const auto cid = static_cast<u8>(((lo >> sh) & 1U) | (((hi >> sh) & 1U) << 1U));
    if (cid == 0U)
    {
        return kNesPal[m_palette[0U] & 0x3FU];
    }
    const u8 at = m_nametable[0x03C0U + (r / 4U) * 8U + (c / 4U)];
    return kNesPal[m_palette[((static_cast<u8>((at >> (((r & 2U) << 1U) | (c & 2U))) & 3U) * 4U) +
                              cid) &
                             0x1FU] &
                   0x3FU];
}

Status NesVm::RenderRgb565(std::span<u16> outFramebuffer) const noexcept
{
    if (outFramebuffer.size() < kTargetPixels)
    {
        return StatusCode::BufferTooSmall;
    }
    constexpr u16 kOffX = (kTargetWidth - kDisplayWidth) / 2U;
    for (u16 y = 0U; y < kTargetHeight; ++y)
    {
        const std::size_t row = static_cast<std::size_t>(y) * kTargetWidth;
        for (u16 x = 0U; x < kTargetWidth; ++x)
        {
            outFramebuffer[row + x] = (x >= kOffX && x < (kOffX + kDisplayWidth))
                                          ? SamplePixel(static_cast<u16>(x - kOffX), y)
                                          : 0U;
        }
    }
    return Status::ok();
}

Expected<std::size_t> NesVm::SaveCheckpoint(std::span<u8> dst) const noexcept
{
    constexpr std::size_t kLen = sizeof(NesCkptHdr) + kFixedBytes;
    if (dst.size() < CheckpointHeader::kEncodedBytes ||
        kLen > (dst.size() - CheckpointHeader::kEncodedBytes))
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    using foundation::Crc32;
    const auto fl = static_cast<u8>((m_joy1Strobe ? 1U : 0U) | (m_ppuAddrHi ? 2U : 0U) |
                                    (m_halted ? 4U : 0U) | (m_romLoaded ? 8U : 0U));
    const NesCkptHdr h{m_prgSize, m_steps,   m_pc,         m_ppuAddr,   m_a,         m_x, m_y, m_sp,
                       m_p,       m_ppuCtrl, m_ppuReadBuf, m_joy1State, m_joy1Shift, fl,  0U,  0U};
    BinaryWriter w{dst.subspan(CheckpointHeader::kEncodedBytes)};
    const bool ok = w.WriteBytes({reinterpret_cast<const u8*>(&h), sizeof(h)}).is_ok() &&
                    w.WriteBytes(m_ram).is_ok() && w.WriteBytes(m_prgRom).is_ok() &&
                    w.WriteBytes(m_chrRom).is_ok() && w.WriteBytes(m_nametable).is_ok() &&
                    w.WriteBytes(m_palette).is_ok();
    const auto pl = w.WrittenSpan();
    BinaryWriter bh{dst.subspan(0U, CheckpointHeader::kEncodedBytes)};
    const bool hk = ok && bh.WriteU32(kCheckpointMagic).is_ok() &&
                    bh.WriteU32(kCheckpointSchemaVersion).is_ok() &&
                    bh.WriteU32(static_cast<u32>(pl.size())).is_ok() &&
                    bh.WriteU32(Crc32::Compute(pl)).is_ok();
    return hk ? Expected<std::size_t>{CheckpointHeader::kEncodedBytes + pl.size()}
              : unexpected(ok ? bh.GetStatus() : w.GetStatus());
}

Status NesVm::RestoreCheckpoint(std::span<const u8> envelope) noexcept
{
    const auto pl =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    BinaryReader r{pl.has_value() ? pl.value() : std::span<const u8>{}};
    NesCkptHdr h{};
    if (!pl.has_value() || !r.ReadBytes({reinterpret_cast<u8*>(&h), sizeof(h)}).is_ok() ||
        h.prgSize > kPrgRomBytes || r.RemainingBytes() != kFixedBytes)
    {
        return pl.has_value() ? StatusCode::CheckpointCorrupt : pl.error();
    }
    if (!r.ReadBytes(m_ram).is_ok() || !r.ReadBytes(m_prgRom).is_ok() ||
        !r.ReadBytes(m_chrRom).is_ok() || !r.ReadBytes(m_nametable).is_ok() ||
        !r.ReadBytes(m_palette).is_ok())
    {
        return StatusCode::CheckpointCorrupt;
    }
    m_prgSize = h.prgSize, m_steps = h.steps, m_pc = h.pc, m_ppuAddr = h.ppuAddr, m_a = h.a,
    m_x = h.x, m_y = h.y, m_sp = h.sp, m_p = h.p, m_ppuCtrl = h.ppuCtrl, m_ppuReadBuf = h.ppuBuf,
    m_joy1State = h.j1, m_joy1Shift = h.j1s, m_joy1Strobe = (h.fl & 1U) != 0U,
    m_ppuAddrHi = (h.fl & 2U) != 0U, m_halted = (h.fl & 4U) != 0U, m_romLoaded = (h.fl & 8U) != 0U;
    return Status::ok();
}

Status NesVm::SynthesizeAudioFrame(u32 sampleRateHz) noexcept
{
    if (m_audioSink == nullptr || sampleRateHz == 0U || (m_apuStatus & 0x03U) == 0U)
    {
        return Status::ok();
    }
    static constexpr std::array<u8, 4U> kDuty{{1U, 2U, 4U, 6U}};
    std::array<std::int16_t, 256U> pcm{};
    bool active = false;
    for (std::size_t ch = 0U; ch < 2U; ++ch)
    {
        const u8 vol = static_cast<u8>(m_apuPulse[ch * 4U] & 0x0FU);
        if ((m_apuStatus & (1U << ch)) == 0U || vol == 0U)
        {
            continue;
        }
        active = true;
        const u32 timer =
            m_apuPulse[ch * 4U + 2U] | (static_cast<u32>(m_apuPulse[ch * 4U + 3U] & 0x07U) << 8U);
        const u32 freq = 1789773U / (16U * (timer + 1U));
        const u32 rawP = sampleRateHz / (freq > 0U ? freq : 1U), period = (rawP >= 2U) ? rawP : 2U;
        const u32 duty = kDuty[(m_apuPulse[ch * 4U] >> 6U) & 3U];
        const auto amp = static_cast<std::int16_t>(vol * 256);
        for (auto& s : pcm)
        {
            const bool hi = ((m_apuPhase[ch]++ % period) * 8U) < (duty * period);
            s = static_cast<std::int16_t>(s + (hi ? amp : static_cast<std::int16_t>(-amp)));
        }
    }
    return active ? m_audioSink->SubmitPcmSamples(pcm, sampleRateHz) : Status::ok();
}

} // namespace gbx::apps::emulators
