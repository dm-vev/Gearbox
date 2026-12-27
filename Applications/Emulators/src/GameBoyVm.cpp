/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   GameBoyVm.cpp
 *
 * Implements LR35902 ALU/CB/branch execution, DMG RGB565 scaling, and
 * CRC-sealed checkpoint serialization with strict size validation.
 */

#include "gbx/Applications/Emulators/GameBoyVm.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::apps::emulators
{
namespace
{
using foundation::BinaryReader;
using foundation::BinaryWriter;
using foundation::CheckpointEnvelope;
using foundation::CheckpointHeader;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
constexpr std::array<u16, 4U> kDmgPal{{0xEF5BU, 0xA66FU, 0x542AU, 0x1A06U}};
constexpr std::size_t kFixedBytes = GameBoyVm::kVramBytes + GameBoyVm::kWramBytes +
                                    GameBoyVm::kOamBytes + GameBoyVm::kIoBytes +
                                    GameBoyVm::kHramBytes;
struct GbCkptHdr
{
    u32 romSize{0U}, steps{0U};
    u16 sp{0U}, pc{0U};
    std::array<u8, 8U> r{};
    u8 bank{1U}, joy{0U}, flags{0U}, pad{0U};
};
[[nodiscard]] Expected<std::size_t> SealEnv(u32 magic, u32 ver, std::span<const u8> pl,
                                            std::span<u8> dst) noexcept
{
    BinaryWriter h{dst.subspan(0U, CheckpointHeader::kEncodedBytes)};
    const bool ok = h.WriteU32(magic).is_ok() && h.WriteU32(ver).is_ok() &&
                    h.WriteU32(static_cast<u32>(pl.size())).is_ok() &&
                    h.WriteU32(foundation::Crc32::Compute(pl)).is_ok();
    return ok ? Expected<std::size_t>{CheckpointHeader::kEncodedBytes + pl.size()}
              : unexpected(h.GetStatus());
}
} // namespace

Status GameBoyVm::SynthesizeAudioFrame(u32 sampleRateHz) noexcept
{
    const auto vol = static_cast<std::int16_t>((m_io[0x12U] >> 4U) & 0x0FU);
    if (m_audioSink == nullptr || sampleRateHz == 0U || (m_io[0x26U] & 0x80U) == 0U ||
        !m_ch1Active || vol == 0)
    {
        return Status::ok();
    }
    static constexpr std::array<u8, 4U> kDuty{{1U, 2U, 4U, 6U}};
    const u32 reg = (static_cast<u32>(m_io[0x14U] & 0x07U) << 8U) | m_io[0x13U];
    const u32 freq = 131072U / (2048U - reg), duty = kDuty[(m_io[0x11U] >> 6U) & 3U];
    const u32 rawP = sampleRateHz / (freq > 0U ? freq : 1U), period = (rawP >= 2U) ? rawP : 2U;
    const auto amp = static_cast<std::int16_t>(vol * 512);
    std::array<std::int16_t, 256U> pcm{};
    for (auto& s : pcm)
    {
        s = (((m_audioPhase++ % period) * 8U) < (duty * period)) ? amp
                                                                 : static_cast<std::int16_t>(-amp);
    }
    return m_audioSink->SubmitPcmSamples(pcm, sampleRateHz);
}

void GameBoyVm::ExecAlu(u8 op, u8 rhs) noexcept
{
    u8 &a = m_r[7U], &f = m_r[6U];
    const u8 cin = ((f & kFlagC) != 0U) ? 1U : 0U;
    if (op <= 1U)
    {
        const u8 c = (op == 1U) ? cin : 0U;
        const auto sum = static_cast<u16>(a + rhs + c);
        const bool h = ((a & 0x0FU) + (rhs & 0x0FU) + c) > 0x0FU;
        a = static_cast<u8>(sum);
        f = static_cast<u8>((a == 0U ? kFlagZ : 0U) | (h ? kFlagH : 0U) |
                            (sum > 0xFFU ? kFlagC : 0U));
    }
    else if (op == 2U || op == 3U || op == 7U)
    {
        const u8 c = (op == 3U) ? cin : 0U;
        const std::int32_t d = static_cast<std::int32_t>(a) - rhs - c;
        const bool h = (a & 0x0FU) < ((rhs & 0x0FU) + c);
        a = (op == 7U) ? a : static_cast<u8>(d);
        f = static_cast<u8>((static_cast<u8>(d) == 0U ? kFlagZ : 0U) | kFlagN | (h ? kFlagH : 0U) |
                            (d < 0 ? kFlagC : 0U));
    }
    else
    {
        a = static_cast<u8>(op == 4U ? (a & rhs) : (op == 5U ? (a ^ rhs) : (a | rhs)));
        f = static_cast<u8>((a == 0U ? kFlagZ : 0U) | (op == 4U ? kFlagH : 0U));
    }
}

void GameBoyVm::ExecCb(u8 sub) noexcept
{
    const auto reg = static_cast<u8>(sub & 7U), grp = static_cast<u8>(sub >> 6U),
               bit = static_cast<u8>((sub >> 3U) & 7U);
    u8 v = GetR8(reg);
    if (grp != 0U)
    {
        const auto m = static_cast<u8>(1U << bit);
        m_r[6U] = (grp == 1U)
                      ? static_cast<u8>((m_r[6U] & kFlagC) | ((v & m) == 0U ? kFlagZ : 0U) | kFlagH)
                      : m_r[6U];
        if (grp != 1U)
        {
            SetR8(reg, static_cast<u8>(grp == 2U ? (v & ~m) : (v | m)));
        }
        return;
    }
    const u8 cin = ((m_r[6U] & kFlagC) != 0U) ? 1U : 0U;
    const bool left = (bit == 0U || bit == 2U || bit == 4U);
    const u8 c = (bit == 6U) ? 0U : (left ? ((v >> 7U) & 1U) : (v & 1U));
    const u8 top = (bit == 1U) ? c : (bit == 3U ? cin : (bit == 5U ? (v >> 7U) : 0U));
    v = (bit == 6U) ? static_cast<u8>((v >> 4U) | (v << 4U))
                    : (left ? static_cast<u8>((v << 1U) | (bit == 0U ? c : (bit == 2U ? cin : 0U)))
                            : static_cast<u8>((v >> 1U) | (top << 7U)));
    SetR8(reg, v);
    m_r[6U] = static_cast<u8>((v == 0U ? kFlagZ : 0U) | (c != 0U ? kFlagC : 0U));
}

Status GameBoyVm::ExecControl(u8 op) noexcept
{
    if (op == 0x18U || op == 0x20U || op == 0x28U || op == 0x30U || op == 0x38U)
    {
        const auto off = static_cast<std::int8_t>(FetchByte());
        m_pc = (op == 0x18U || TestCond(static_cast<u8>((op - 0x20U) >> 3U)))
                   ? static_cast<u16>(static_cast<std::int32_t>(m_pc) + off)
                   : m_pc;
        return Status::ok();
    }
    if (op == 0xC3U || op == 0xC2U || op == 0xCAU || op == 0xD2U || op == 0xDAU || op == 0xCDU ||
        op == 0xC4U || op == 0xCCU || op == 0xD4U || op == 0xDCU)
    {
        const bool call = (op & 4U) != 0U || op == 0xCDU;
        const u16 dst = FetchWord();
        const bool tk = op == 0xC3U || op == 0xCDU ||
                        TestCond(static_cast<u8>((op - (call ? 0xC4U : 0xC2U)) >> 3U));
        if (tk && call)
        {
            PushWord(m_pc);
        }
        return (m_pc = tk ? dst : m_pc), Status::ok();
    }
    if (op == 0xC9U || op == 0xD9U || op == 0xC0U || op == 0xC8U || op == 0xD0U || op == 0xD8U)
    {
        const bool tk = op == 0xC9U || op == 0xD9U || TestCond(static_cast<u8>((op - 0xC0U) >> 3U));
        m_pc = tk ? PopWord() : m_pc, m_ime = (tk && op == 0xD9U) ? true : m_ime;
        return Status::ok();
    }
    if ((op & 0xC7U) == 0xC7U)
    {
        PushWord(m_pc), m_pc = static_cast<u16>(op & 0x38U);
        return Status::ok();
    }
    return StatusCode::NotSupported;
}

Status GameBoyVm::ExecMisc(u8 op) noexcept
{
    const auto p = static_cast<u8>((op >> 4U) & 3U);
    if ((op & 0xCFU) == 0x01U || (op & 0xCFU) == 0x03U || (op & 0xCFU) == 0x0BU)
    {
        SetPair(p, (op & 0xCFU) == 0x01U
                       ? FetchWord()
                       : static_cast<u16>(GetPair(p) + ((op & 8U) == 0U ? 1U : -1U)));
        return Status::ok();
    }
    if ((op & 0xCFU) == 0xC5U || (op & 0xCFU) == 0xC1U)
    {
        if ((op & 4U) != 0U)
        {
            PushWord(p == 3U ? static_cast<u16>((static_cast<u16>(m_r[7U]) << 8U) | m_r[6U])
                             : GetPair(p));
        }
        else if (const u16 v = PopWord(); p == 3U)
        {
            m_r[7U] = static_cast<u8>(v >> 8U);
            m_r[6U] = static_cast<u8>(v & 0xF0U);
        }
        else
        {
            SetPair(p, v);
        }
        return Status::ok();
    }
    if ((op & 0xC7U) == 0x02U || op == 0xE0U || op == 0xF0U || op == 0xEAU || op == 0xFAU)
    {
        const bool imm = (op >= 0xE0U);
        const bool hl = (!imm && op >= 0x20U);
        const u16 a = imm ? ((op == 0xE0U || op == 0xF0U) ? static_cast<u16>(0xFF00U + FetchByte())
                                                          : FetchWord())
                          : (hl ? RegHl() : GetPair(p));
        if (imm ? ((op & 0x10U) != 0U) : ((op & 8U) != 0U))
        {
            m_r[7U] = ReadByte(a);
        }
        else
        {
            WriteByte(a, m_r[7U]);
        }
        if (hl)
        {
            SetPair(2U, static_cast<u16>(a + ((op & 0x10U) == 0U ? 1U : -1U)));
        }
        return Status::ok();
    }
    return ExecControl(op);
}

Status GameBoyVm::StepInstruction() noexcept
{
    if (!m_romLoaded || m_halted)
    {
        return m_romLoaded ? Status::ok() : StatusCode::InvalidState;
    }
    const u8 op = FetchByte();
    ++m_steps;
    if (op == 0x00U || op == 0x76U || op == 0xF3U || op == 0xFBU || op == 0xE9U || op == 0xCBU)
    {
        m_halted = (op == 0x76U) ? true : m_halted;
        m_ime = (op == 0xFBU) ? true : ((op == 0xF3U) ? false : m_ime);
        m_pc = (op == 0xE9U) ? RegHl() : m_pc;
        if (op == 0xCBU)
        {
            ExecCb(FetchByte());
        }
        return Status::ok();
    }
    const auto dst = static_cast<u8>((op >> 3U) & 7U);
    if (op >= 0x40U && op <= 0x7FU)
    {
        SetR8(dst, GetR8(op & 7U));
        return Status::ok();
    }
    if ((op >= 0x80U && op <= 0xBFU) || (op & 0xC7U) == 0xC6U)
    {
        ExecAlu(dst, (op >= 0xC0U) ? FetchByte() : GetR8(op & 7U));
        return Status::ok();
    }
    if ((op & 0xC7U) == 0x06U || (op & 0xC6U) == 0x04U)
    {
        if ((op & 0xC7U) == 0x06U)
        {
            SetR8(dst, FetchByte());
        }
        else
        {
            ExecIncDec(dst, (op & 1U) != 0U);
        }
        return Status::ok();
    }
    return ExecMisc(op);
}

Status GameBoyVm::RenderRgb565(std::span<u16> outFramebuffer) const noexcept
{
    if (outFramebuffer.size() < kTargetPixels)
    {
        return StatusCode::BufferTooSmall;
    }
    const bool on = (m_io[0x40U] & 0x81U) == 0x81U;
    for (u16 dy = 0U; dy < kTargetHeight; ++dy)
    {
        const auto my =
            static_cast<u8>((static_cast<u32>(dy) * kDisplayHeight) / kTargetHeight + m_io[0x42U]);
        const std::size_t row = static_cast<std::size_t>(dy) * kTargetWidth;
        for (u16 dx = 0U; dx < kTargetWidth; ++dx)
        {
            outFramebuffer[row + dx] =
                kDmgPal[(on ? SamplePixel(m_io[0x40U], static_cast<u8>(dx / 2U + m_io[0x43U]), my)
                            : 0U) &
                        3U];
        }
    }
    return Status::ok();
}

Expected<std::size_t> GameBoyVm::SaveCheckpoint(std::span<u8> dst) const noexcept
{
    const std::size_t len = sizeof(GbCkptHdr) + kFixedBytes + m_romSize;
#if SIZE_MAX > UINT32_MAX
    if (len > 0xFFFFFFFFULL)
    {
        return unexpected(Status{StatusCode::OutOfRange});
    }
#endif
    if (dst.size() < CheckpointHeader::kEncodedBytes ||
        len > (dst.size() - CheckpointHeader::kEncodedBytes))
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }
    const auto fl =
        static_cast<u8>((m_ime ? 1U : 0U) | (m_halted ? 2U : 0U) | (m_romLoaded ? 4U : 0U));
    const GbCkptHdr h{m_romSize, m_steps, m_sp, m_pc, m_r, m_romBank, m_joypad, fl, 0U};
    BinaryWriter w{dst.subspan(CheckpointHeader::kEncodedBytes)};
    const bool ok = w.WriteBytes({reinterpret_cast<const u8*>(&h), sizeof(h)}).is_ok() &&
                    w.WriteBytes(m_vram).is_ok() && w.WriteBytes(m_wram).is_ok() &&
                    w.WriteBytes(m_oam).is_ok() && w.WriteBytes(m_io).is_ok() &&
                    w.WriteBytes(m_hram).is_ok() && w.WriteBytes({m_rom.data(), m_romSize}).is_ok();
    return ok ? SealEnv(kCheckpointMagic, kCheckpointSchemaVersion, w.WrittenSpan(), dst)
              : unexpected(w.GetStatus());
}

Status GameBoyVm::RestoreCheckpoint(std::span<const u8> envelope) noexcept
{
    const auto pl =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    if (!pl.has_value())
    {
        return pl.error();
    }
    BinaryReader r{pl.value()};
    GbCkptHdr h{};
    if (!r.ReadBytes({reinterpret_cast<u8*>(&h), sizeof(h)}).is_ok() || h.romSize > kMaxRomBytes ||
        h.bank == 0U || r.RemainingBytes() != (kFixedBytes + h.romSize))
    {
        return StatusCode::CheckpointCorrupt;
    }
    if (!r.ReadBytes(m_vram).is_ok() || !r.ReadBytes(m_wram).is_ok() ||
        !r.ReadBytes(m_oam).is_ok() || !r.ReadBytes(m_io).is_ok() || !r.ReadBytes(m_hram).is_ok() ||
        !r.ReadBytes({m_rom.data(), h.romSize}).is_ok())
    {
        return StatusCode::CheckpointCorrupt;
    }
    m_romSize = h.romSize, m_steps = h.steps, m_sp = h.sp, m_pc = h.pc, m_r = h.r, m_r[6U] &= 0xF0U,
    m_romBank = h.bank, m_joypad = h.joy, m_ime = (h.flags & 1U) != 0U,
    m_halted = (h.flags & 2U) != 0U, m_romLoaded = (h.flags & 4U) != 0U;
    return Status::ok();
}

} // namespace gbx::apps::emulators
