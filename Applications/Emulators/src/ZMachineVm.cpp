/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — Applications (World1) | Module: GbxApplications | File: ZMachineVm.cpp
 * Implements Z-Machine v3 decoding, ZSCII text output, and CRC-32 checkpoints.
 */
#include "gbx/Applications/Emulators/ZMachineVm.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include <algorithm>

namespace gbx::apps::emulators
{
namespace
{
using namespace gbx::foundation;
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
constexpr char kAlpha[3][27] = {"abcdefghijklmnopqrstuvwxyz", "ABCDEFGHIJKLMNOPQRSTUVWXYZ",
                                " \n0123456789.,!?_#'\"/\\-:()"};
struct ZmHdr
{
    u32 storySize{0U}, pc{0U}, steps{0U}, tHead{0U}, tLen{0U}, tTotal{0U};
    u16 hi{0U}, st{0U}, di{0U}, gl{0U};
    u8 ver{0U}, fd{0U}, esp{0U}, fl{0U};
};
} // namespace

u32 ZMachineVm::PrintZString(u32 addr) noexcept
{
    u8 shift = 0U, st = 0U;
    u16 hi = 0U;
    while (addr + 1U < m_storySize)
    {
        const u16 w = ReadU16(addr);
        addr += 2U;
        for (int i = 2; i >= 0; --i)
        {
            const auto zc = static_cast<u8>((w >> (i * 5)) & 0x1FU);
            if (st != 0U)
            {
                hi = (st == 1U) ? static_cast<u16>(zc << 5U) : hi;
                if (st == 2U)
                {
                    EmitChar(static_cast<char>(hi | zc));
                }
                st = (st == 1U) ? 2U : 0U, shift = (st == 0U) ? 0U : shift;
            }
            else if (zc == 4U || zc == 5U || (shift == 2U && zc == 6U))
            {
                st = (zc == 6U) ? 1U : 0U, shift = (zc == 6U) ? shift : static_cast<u8>(zc - 3U);
            }
            else
            {
                if (zc == 0U || zc >= 6U)
                {
                    EmitChar(zc == 0U ? ' ' : kAlpha[shift][zc - 6U]);
                }
                shift = 0U;
            }
        }
        if ((w & 0x8000U) != 0U)
        {
            break;
        }
    }
    return addr;
}

void ZMachineVm::ApplyBranch(bool cond) noexcept
{
    const u8 b0 = FetchU8();
    const auto raw =
        ((b0 & 0x40U) != 0U)
            ? static_cast<std::int32_t>(b0 & 0x3FU)
            : static_cast<std::int32_t>((static_cast<u16>(b0 & 0x3FU) << 8U) | FetchU8());
    const std::int32_t off = ((b0 & 0x40U) == 0U && (raw & 0x2000) != 0) ? (raw - 0x4000) : raw;
    if (cond == ((b0 & 0x80U) == 0U))
    {
        return;
    }
    if (off == 0 || off == 1)
    {
        static_cast<void>(ExecReturn(static_cast<u16>(off)));
    }
    else
    {
        m_pc = static_cast<u32>(static_cast<std::int32_t>(m_pc) + off - 2);
    }
}

Status ZMachineVm::ExecCall(std::span<const u16> args) noexcept
{
    const u8 dst = FetchU8();
    if (args.empty() || args[0U] == 0U)
    {
        return WriteVar(dst, 0U, false);
    }
    const u32 addr = (m_pagedStory != nullptr) ? m_pagedStory->UnpackRoutineAddr(args[0U])
                                               : (static_cast<u32>(args[0U]) * 2U);
    if (m_frameDepth >= kMaxFrames || addr >= m_storySize || ReadU8(addr) > kMaxLocals)
    {
        return (addr < m_storySize && m_frameDepth < kMaxFrames) ? StatusCode::MalformedPayload
                                                                 : StatusCode::OutOfRange;
    }
    CallFrame& f = m_frames[m_frameDepth++];
    f = {m_pc, dst, 1U, m_evalSp, ReadU8(addr), {}};
    u32 p = addr + 1U;
    for (u8 i = 0U; i < f.localCount; ++i, p += 2U)
    {
        f.locals[i] = (i + 1U < args.size()) ? args[i + 1U] : ReadU16(p);
    }
    m_pc = p;
    return Status::ok();
}

Status ZMachineVm::Exec1Op(u8 op, u16 a) noexcept
{
    if (op == 0x00U || op == 0x0BU || op == 0x0CU || op == 0x07U || op == 0x0DU)
    {
        if (op == 0x0BU)
        {
            return ExecReturn(a);
        }
        if (op == 0x00U)
        {
            ApplyBranch(a == 0U);
        }
        else if (op == 0x0CU)
        {
            m_pc = static_cast<u32>(static_cast<std::int32_t>(m_pc) + static_cast<std::int16_t>(a) -
                                    2);
        }
        else
        {
            const u32 paddr = (m_pagedStory != nullptr) ? m_pagedStory->UnpackRoutineAddr(a)
                                                        : (static_cast<u32>(a) * 2U);
            static_cast<void>(PrintZString(op == 0x0DU ? paddr : a));
        }
        return Status::ok();
    }
    if (op != 0x05U && op != 0x06U && op != 0x0EU)
    {
        return StatusCode::NotSupported;
    }
    const auto v = ReadVar(static_cast<u8>(a), true);
    if (!v.has_value())
    {
        return v.error();
    }
    const auto nv = static_cast<u16>(v.value() + (op == 0x05U ? 1U : -1U));
    return (op == 0x0EU) ? WriteVar(FetchU8(), v.value(), false)
                         : WriteVar(static_cast<u8>(a), nv, true);
}

Status ZMachineVm::Exec2Op(u8 op, std::span<const u16> args) noexcept
{
    if (args.size() < 2U)
    {
        return StatusCode::MalformedPayload;
    }
    const auto a = args[0U], b = args[1U];
    if (op == 0x01U || op == 0x02U || op == 0x03U)
    {
        bool m = (op == 0x02U) ? (static_cast<std::int16_t>(a) < static_cast<std::int16_t>(b))
                               : (static_cast<std::int16_t>(a) > static_cast<std::int16_t>(b));
        for (std::size_t i = 1U; op == 0x01U && i < args.size(); ++i)
        {
            m = (i == 1U) ? (a == args[i]) : (m || a == args[i]);
        }
        ApplyBranch(m);
        return Status::ok();
    }
    if (op == 0x0DU)
    {
        return WriteVar(static_cast<u8>(a), b, true);
    }
    if ((op == 0x17U || op == 0x18U) && b == 0U)
    {
        return StatusCode::OutOfRange;
    }
    const auto sa = static_cast<std::int16_t>(a), sb = static_cast<std::int16_t>(b);
    if (op == 0x08U || op == 0x09U)
    {
        return WriteVar(FetchU8(), op == 0x08U ? (a | b) : (a & b), false);
    }
    if (op < 0x14U || op > 0x18U)
    {
        return StatusCode::NotSupported;
    }
    const auto d = static_cast<std::int16_t>((sb != 0) ? sb : 1);
    const std::array<u16, 5U> tbl{{static_cast<u16>(sa + sb), static_cast<u16>(sa - sb),
                                   static_cast<u16>(sa * sb), static_cast<u16>(sa / d),
                                   static_cast<u16>(sa % d)}};
    return WriteVar(FetchU8(), tbl[op - 0x14U], false);
}

Status ZMachineVm::ExecVar(u8 op, std::span<const u16> args) noexcept
{
    if (op == 0x00U)
    {
        return ExecCall(args);
    }
    if (args.empty())
    {
        return StatusCode::NotSupported;
    }
    if (op == 0x05U || op == 0x06U)
    {
        op == 0x05U ? EmitChar(static_cast<char>(args[0U] & 0x7FU))
                    : EmitSignedNum(static_cast<std::int16_t>(args[0U]));
        return Status::ok();
    }
    if (op == 0x08U)
    {
        return WriteVar(0U, args[0U], false);
    }
    if (op == 0x09U)
    {
        const auto v = ReadVar(0U, false);
        return v.has_value() ? WriteVar(static_cast<u8>(args[0U]), v.value(), true) : v.error();
    }
    return StatusCode::NotSupported;
}

Status ZMachineVm::StepInstruction() noexcept
{
    if (!m_loaded || m_quit || m_pc >= m_storySize)
    {
        return !m_loaded ? StatusCode::InvalidState
                         : (m_quit ? Status::ok() : StatusCode::OutOfRange);
    }
    const u8 b = FetchU8();
    ++m_steps;
    std::array<u16, 4U> args{};
    std::size_t n = 0U;
    if ((b & 0xC0U) == 0xC0U)
    {
        const u8 ty = FetchU8();
        for (std::size_t i = 0U; i < 4U && ((ty >> (6U - i * 2U)) & 3U) != 3U; ++i)
        {
            const auto v = DecodeOperand(static_cast<u8>((ty >> (6U - i * 2U)) & 3U));
            if (!v.has_value())
            {
                return v.error();
            }
            args[n++] = v.value();
        }
        return ((b & 0x20U) == 0U) ? Exec2Op(b & 0x1FU, {args.data(), n})
                                   : ExecVar(b & 0x1FU, {args.data(), n});
    }
    if ((b & 0xC0U) == 0x80U)
    {
        const auto t = static_cast<u8>((b >> 4U) & 3U);
        const auto v = (t == 3U) ? Expected<u16>{0U} : DecodeOperand(t);
        return (t == 3U) ? Exec0Op(b & 0x0FU)
                         : (v.has_value() ? Exec1Op(b & 0x0FU, v.value()) : v.error());
    }
    const auto v0 = DecodeOperand((b & 0x40U) != 0U ? 2U : 1U),
               v1 = DecodeOperand((b & 0x20U) != 0U ? 2U : 1U);
    if (!v0.has_value() || !v1.has_value())
    {
        return !v0.has_value() ? v0.error() : v1.error();
    }
    args = {v0.value(), v1.value(), 0U, 0U};
    return Exec2Op(b & 0x1FU, {args.data(), 2U});
}

Expected<std::size_t> ZMachineVm::SaveCheckpoint(std::span<u8> dst) const noexcept
{
    const u32 savedSize =
        (m_storySize < kMaxStoryBytes) ? m_storySize : static_cast<u32>(kMaxStoryBytes);
    const std::size_t len =
        sizeof(ZmHdr) + sizeof(m_frames) + sizeof(m_evalStack) + kTranscriptBytes + savedSize;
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
    const ZmHdr h{m_storySize,     m_pc,
                  m_steps,         m_transcriptHead,
                  m_transcriptLen, m_totalChars,
                  m_highMemBase,   m_staticMemBase,
                  m_dictBase,      m_globalsBase,
                  m_version,       m_frameDepth,
                  m_evalSp,        static_cast<u8>((m_loaded ? 1U : 0U) | (m_quit ? 2U : 0U))};
    BinaryWriter w{dst.subspan(CheckpointHeader::kEncodedBytes)};
    const std::array<std::span<const u8>, 5U> parts{
        {{reinterpret_cast<const u8*>(&h), sizeof(h)},
         {reinterpret_cast<const u8*>(m_frames.data()), sizeof(m_frames)},
         {reinterpret_cast<const u8*>(m_evalStack.data()), sizeof(m_evalStack)},
         {reinterpret_cast<const u8*>(m_transcript.data()), kTranscriptBytes},
         {m_memory.data(), savedSize}}};
    bool ok = true;
    for (const auto& part : parts)
    {
        ok = ok && w.WriteBytes(part).is_ok();
    }
    const auto pl = w.WrittenSpan();
    BinaryWriter bh{dst.subspan(0U, CheckpointHeader::kEncodedBytes)};
    const bool hk = ok && bh.WriteU32(kCheckpointMagic).is_ok() &&
                    bh.WriteU32(kCheckpointSchemaVersion).is_ok() &&
                    bh.WriteU32(static_cast<u32>(pl.size())).is_ok() &&
                    bh.WriteU32(Crc32::Compute(pl)).is_ok();
    return hk ? Expected<std::size_t>{CheckpointHeader::kEncodedBytes + pl.size()}
              : unexpected(ok ? bh.GetStatus() : w.GetStatus());
}

Status ZMachineVm::RestoreCheckpoint(std::span<const u8> envelope) noexcept
{
    const auto pl =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    BinaryReader r{pl.has_value() ? pl.value() : std::span<const u8>{}};
    ZmHdr h{};
    constexpr std::size_t kTail = sizeof(m_frames) + sizeof(m_evalStack) + kTranscriptBytes;
    if (!pl.has_value() || !r.ReadBytes({reinterpret_cast<u8*>(&h), sizeof(h)}).is_ok() ||
        (m_pagedStory ? h.storySize != m_pagedStory->SizeBytes() : h.storySize > kMaxStoryBytes) ||
        h.fd > kMaxFrames || h.esp > kEvalStackDepth || h.tHead >= kTranscriptBytes ||
        h.tLen > kTranscriptBytes || (h.storySize > 0U && h.pc >= h.storySize) ||
        r.RemainingBytes() != (kTail + std::min<std::size_t>(h.storySize, kMaxStoryBytes)))
    {
        return pl.has_value() ? StatusCode::CheckpointCorrupt : pl.error();
    }
    if (!r.ReadBytes({reinterpret_cast<u8*>(m_frames.data()), sizeof(m_frames)}).is_ok() ||
        !r.ReadBytes({reinterpret_cast<u8*>(m_evalStack.data()), sizeof(m_evalStack)}).is_ok() ||
        !r.ReadBytes({reinterpret_cast<u8*>(m_transcript.data()), kTranscriptBytes}).is_ok() ||
        !r.ReadBytes({m_memory.data(), std::min<std::size_t>(h.storySize, kMaxStoryBytes)}).is_ok())
    {
        return StatusCode::CheckpointCorrupt;
    }
    m_storySize = h.storySize, m_pc = h.pc, m_steps = h.steps, m_transcriptHead = h.tHead,
    m_transcriptLen = h.tLen, m_totalChars = h.tTotal, m_highMemBase = h.hi, m_staticMemBase = h.st,
    m_dictBase = h.di, m_globalsBase = h.gl, m_version = h.ver, m_frameDepth = h.fd,
    m_evalSp = h.esp, m_loaded = (h.fl & 1U) != 0U, m_quit = (h.fl & 2U) != 0U;
    return Status::ok();
}

} // namespace gbx::apps::emulators
