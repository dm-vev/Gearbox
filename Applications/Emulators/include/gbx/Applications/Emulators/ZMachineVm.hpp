/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   ZMachineVm.hpp
 *
 * Declares the deterministic Z-Machine v3 interactive-fiction VM with static
 * story memory, call frames, ZSCII decoding, transcript ring, and checkpoints.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Applications/Emulators/ZMachinePagedStory.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::emulators
{

/// Minimal deterministic Z-Machine v3 interactive-fiction VM with static storage,
/// ZSCII 5-bit alphabet decoding, transcript ring buffer, and CRC-32 checkpoints.
class ZMachineVm
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x5A4D3356U, kCheckpointSchemaVersion = 1U;
    static constexpr std::uint8_t kSupportedVersion = 3U;
    static constexpr std::size_t kHeaderBytes = 64U, kMaxStoryBytes = 16384U;
    static constexpr std::size_t kMaxFrames = 16U, kMaxLocals = 15U;
    static constexpr std::size_t kEvalStackDepth = 64U, kTranscriptBytes = 1024U;

    /// Single routine invocation frame stored on the static call stack.
    struct CallFrame
    {
        std::uint32_t returnPc{0U};
        std::uint8_t storeVar{0U};
        std::uint8_t hasStore{0U};
        std::uint8_t stackBase{0U};
        std::uint8_t localCount{0U};
        std::array<std::uint16_t, kMaxLocals> locals{};
    };

    ZMachineVm() noexcept { Reset(); }

    void Reset() noexcept
    {
        m_frames = {};
        m_evalStack.fill(0U);
        ClearTranscript();
        m_pc = m_steps = m_frameDepth = m_evalSp = 0U;
        m_quit = false;
        m_version = (m_loaded && m_storySize >= kHeaderBytes) ? ReadU8(0U) : 0U;
        m_highMemBase = (m_version != 0U) ? ReadU16(0x04U) : 0U;
        m_pc = (m_version != 0U) ? ReadU16(0x06U) : 0U;
        m_dictBase = (m_version != 0U) ? ReadU16(0x08U) : 0U;
        m_globalsBase = (m_version != 0U) ? ReadU16(0x0CU) : 0U;
        m_staticMemBase = (m_version != 0U) ? ReadU16(0x0EU) : 0U;
    }

    void ClearTranscript() noexcept
    {
        m_transcript.fill('\0');
        m_transcriptHead = m_transcriptLen = m_totalChars = 0U;
    }

    [[nodiscard]] foundation::Status LoadStory(std::span<const std::uint8_t> storyBytes) noexcept
    {
        if (storyBytes.size() < kHeaderBytes || storyBytes.size() > kMaxStoryBytes)
        {
            return foundation::StatusCode::OutOfRange;
        }
        if (storyBytes[0U] != kSupportedVersion)
        {
            return foundation::StatusCode::NotSupported;
        }
        const auto initPc = static_cast<std::uint16_t>(
            (static_cast<std::uint16_t>(storyBytes[6U]) << 8U) | storyBytes[7U]);
        if (initPc >= storyBytes.size())
        {
            return foundation::StatusCode::MalformedPayload;
        }
        m_memory.fill(0U);
        for (std::size_t i = 0U; i < storyBytes.size(); ++i)
        {
            m_memory[i] = storyBytes[i];
        }
        m_storySize = static_cast<std::uint32_t>(storyBytes.size());
        m_loaded = true;
        Reset();
        return foundation::Status::ok();
    }

    void AttachPagedStory(ZMachinePagedStory* story) noexcept
    {
        m_pagedStory = story;
        if (story == nullptr)
        {
            return;
        }
        const std::size_t dyn =
            (story->SizeBytes() < kMaxStoryBytes) ? story->SizeBytes() : kMaxStoryBytes;
        m_memory.fill(0U);
        for (std::size_t i = 0U; i < dyn; ++i)
        {
            m_memory[i] = story->ReadU8(static_cast<std::uint32_t>(i));
        }
        m_storySize = static_cast<std::uint32_t>(story->SizeBytes());
        m_loaded =
            (m_storySize >= kHeaderBytes && (story->Version() == 3U || story->Version() == 5U));
        Reset();
    }

    [[nodiscard]] std::uint8_t ReadMemoryByte(std::uint32_t addr) const noexcept
    {
        return ReadU8(addr);
    }

    /// Fetches and executes one Z-Machine v3 instruction.
    [[nodiscard]] foundation::Status StepInstruction() noexcept;
    /// Runs up to @p count instructions until completion, quit, or error.
    [[nodiscard]] foundation::Status RunSteps(std::uint32_t count) noexcept
    {
        for (std::uint32_t i = 0U; i < count && !m_quit; ++i)
        {
            if (const foundation::Status st = StepInstruction(); !st.is_ok())
            {
                return st;
            }
        }
        return foundation::Status::ok();
    }

    /// Copies the oldest-to-newest bytes of the transcript ring buffer into @p outBuffer.
    [[nodiscard]] std::size_t CopyTranscript(std::span<char> outBuffer) const noexcept
    {
        const std::size_t n =
            (outBuffer.size() < m_transcriptLen) ? outBuffer.size() : m_transcriptLen;
        const std::size_t s =
            (m_transcriptHead + kTranscriptBytes - m_transcriptLen) % kTranscriptBytes;
        for (std::size_t i = 0U; i < n; ++i)
        {
            outBuffer[i] = m_transcript[(s + i) % kTranscriptBytes];
        }
        return n;
    }

    /// Serializes VM headers, call stack, eval stack, transcript, and story memory.
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> dst) const noexcept;
    /// Validates and restores full Z-Machine state from a CRC-sealed envelope.
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

    [[nodiscard]] std::uint8_t Version() const noexcept { return m_version; }
    [[nodiscard]] std::uint16_t HighMemBase() const noexcept { return m_highMemBase; }
    [[nodiscard]] std::uint16_t StaticMemBase() const noexcept { return m_staticMemBase; }
    [[nodiscard]] std::uint16_t DictionaryBase() const noexcept { return m_dictBase; }
    [[nodiscard]] std::uint16_t GlobalsBase() const noexcept { return m_globalsBase; }
    [[nodiscard]] std::uint32_t ProgramCounter() const noexcept { return m_pc; }
    [[nodiscard]] std::uint8_t CallDepth() const noexcept { return m_frameDepth; }
    [[nodiscard]] std::uint8_t EvalStackSize() const noexcept { return m_evalSp; }
    [[nodiscard]] std::uint16_t ReadGlobal(std::uint8_t index) const noexcept
    {
        return ReadU16(static_cast<std::uint32_t>(m_globalsBase) +
                       static_cast<std::uint32_t>(index) * 2U);
    }
    [[nodiscard]] std::uint32_t TranscriptLength() const noexcept { return m_transcriptLen; }
    [[nodiscard]] std::uint32_t TotalCharsOutput() const noexcept { return m_totalChars; }
    [[nodiscard]] std::uint32_t StepCount() const noexcept { return m_steps; }
    [[nodiscard]] bool IsRunning() const noexcept { return m_loaded && !m_quit; }
    [[nodiscard]] bool HasQuit() const noexcept { return m_quit; }

private:
    [[nodiscard]] std::uint8_t ReadU8(std::uint32_t addr) const noexcept
    {
        if (m_pagedStory != nullptr)
        {
            const std::uint32_t dynLimit =
                (m_staticMemBase >= kHeaderBytes && m_staticMemBase <= kMaxStoryBytes)
                    ? static_cast<std::uint32_t>(m_staticMemBase)
                    : static_cast<std::uint32_t>(kMaxStoryBytes);
            if (addr >= dynLimit)
            {
                return m_pagedStory->ReadU8(addr);
            }
        }
        return (addr < m_storySize && addr < kMaxStoryBytes) ? m_memory[addr] : 0U;
    }
    [[nodiscard]] std::uint16_t ReadU16(std::uint32_t addr) const noexcept
    {
        return static_cast<std::uint16_t>((static_cast<std::uint16_t>(ReadU8(addr)) << 8U) |
                                          ReadU8(addr + 1U));
    }
    void WriteU16(std::uint32_t addr, std::uint16_t val) noexcept
    {
        if (addr + 1U < m_storySize && addr + 1U < kMaxStoryBytes)
        {
            m_memory[addr] = static_cast<std::uint8_t>(val >> 8U);
            m_memory[addr + 1U] = static_cast<std::uint8_t>(val & 0xFFU);
        }
    }
    [[nodiscard]] std::uint8_t FetchU8() noexcept { return ReadU8(m_pc++); }
    [[nodiscard]] std::uint16_t FetchU16() noexcept
    {
        const std::uint16_t hi = FetchU8();
        return static_cast<std::uint16_t>((hi << 8U) | FetchU8());
    }
    void EmitChar(char ch) noexcept
    {
        m_transcript[m_transcriptHead] = ch;
        m_transcriptHead = (m_transcriptHead + 1U) % static_cast<std::uint32_t>(kTranscriptBytes);
        m_transcriptLen += (m_transcriptLen < kTranscriptBytes) ? 1U : 0U;
        ++m_totalChars;
    }
    [[nodiscard]] foundation::Expected<std::uint16_t> ReadVar(std::uint8_t var,
                                                              bool indirect) noexcept
    {
        if (var == 0U)
        {
            return (m_evalSp == 0U)
                       ? foundation::Expected<std::uint16_t>{foundation::StatusCode::InvalidState}
                       : foundation::Expected<std::uint16_t>{indirect ? m_evalStack[m_evalSp - 1U]
                                                                      : m_evalStack[--m_evalSp]};
        }
        if (var <= 15U)
        {
            return (m_frameDepth == 0U || (var - 1U) >= m_frames[m_frameDepth - 1U].localCount)
                       ? foundation::Expected<std::uint16_t>{foundation::StatusCode::OutOfRange}
                       : foundation::Expected<std::uint16_t>{
                             m_frames[m_frameDepth - 1U].locals[var - 1U]};
        }
        return ReadGlobal(static_cast<std::uint8_t>(var - 16U));
    }
    [[nodiscard]] foundation::Status WriteVar(std::uint8_t var, std::uint16_t val,
                                              bool indirect) noexcept
    {
        if (var == 0U)
        {
            if (indirect ? (m_evalSp == 0U) : (m_evalSp >= kEvalStackDepth))
            {
                return indirect ? foundation::StatusCode::InvalidState
                                : foundation::StatusCode::OutOfRange;
            }
            m_evalStack[indirect ? (m_evalSp - 1U) : (m_evalSp++)] = val;
            return foundation::Status::ok();
        }
        if (var <= 15U)
        {
            if (m_frameDepth == 0U || (var - 1U) >= m_frames[m_frameDepth - 1U].localCount)
            {
                return foundation::StatusCode::OutOfRange;
            }
            m_frames[m_frameDepth - 1U].locals[var - 1U] = val;
            return foundation::Status::ok();
        }
        WriteU16(static_cast<std::uint32_t>(m_globalsBase) +
                     static_cast<std::uint32_t>(var - 16U) * 2U,
                 val);
        return foundation::Status::ok();
    }
    [[nodiscard]] foundation::Expected<std::uint16_t> DecodeOperand(std::uint8_t type) noexcept
    {
        return (type == 0U) ? foundation::Expected<std::uint16_t>{FetchU16()}
                            : ((type == 1U) ? foundation::Expected<std::uint16_t>{FetchU8()}
                                            : ReadVar(FetchU8(), false));
    }
    [[nodiscard]] foundation::Status ExecReturn(std::uint16_t val) noexcept
    {
        if (m_frameDepth == 0U)
        {
            m_quit = true;
            return foundation::Status::ok();
        }
        const CallFrame f = m_frames[--m_frameDepth];
        m_pc = f.returnPc;
        m_evalSp = f.stackBase;
        return (f.hasStore != 0U) ? WriteVar(f.storeVar, val, false) : foundation::Status::ok();
    }
    void EmitSignedNum(std::int16_t val) noexcept
    {
        std::uint32_t mag = (val < 0) ? static_cast<std::uint32_t>(-static_cast<std::int32_t>(val))
                                      : static_cast<std::uint32_t>(val);
        if (val < 0)
        {
            EmitChar('-');
        }
        std::array<char, 8U> d{};
        std::size_t n = 0U;
        do
        {
            d[n++] = static_cast<char>('0' + (mag % 10U));
            mag /= 10U;
        } while (mag > 0U && n < d.size());
        while (n > 0U)
        {
            EmitChar(d[--n]);
        }
    }
    [[nodiscard]] std::uint32_t PrintZString(std::uint32_t addr) noexcept;
    void ApplyBranch(bool cond) noexcept;
    [[nodiscard]] foundation::Status ExecCall(std::span<const std::uint16_t> args) noexcept;
    [[nodiscard]] foundation::Status Exec0Op(std::uint8_t op) noexcept
    {
        if (op == 0x00U || op == 0x01U)
        {
            return ExecReturn(op == 0x00U ? 1U : 0U);
        }
        if (op == 0x02U || op == 0x03U)
        {
            m_pc = PrintZString(m_pc);
            if (op == 0x03U)
            {
                EmitChar('\n');
                return ExecReturn(1U);
            }
            return foundation::Status::ok();
        }
        m_quit = (op == 0x0AU) ? true : m_quit;
        if (op == 0x0BU)
        {
            EmitChar('\n');
        }
        return (op == 0x04U || op == 0x0AU || op == 0x0BU) ? foundation::Status::ok()
                                                           : foundation::StatusCode::NotSupported;
    }
    [[nodiscard]] foundation::Status Exec1Op(std::uint8_t op, std::uint16_t a) noexcept;
    [[nodiscard]] foundation::Status Exec2Op(std::uint8_t op,
                                             std::span<const std::uint16_t> args) noexcept;
    [[nodiscard]] foundation::Status ExecVar(std::uint8_t op,
                                             std::span<const std::uint16_t> args) noexcept;

    std::array<std::uint8_t, kMaxStoryBytes> m_memory{};
    std::array<CallFrame, kMaxFrames> m_frames{};
    std::array<std::uint16_t, kEvalStackDepth> m_evalStack{};
    std::array<char, kTranscriptBytes> m_transcript{};
    std::uint32_t m_storySize{0U}, m_pc{0U}, m_steps{0U};
    std::uint32_t m_transcriptHead{0U}, m_transcriptLen{0U}, m_totalChars{0U};
    std::uint16_t m_highMemBase{0U}, m_staticMemBase{0U}, m_dictBase{0U}, m_globalsBase{0U};
    std::uint8_t m_version{0U}, m_frameDepth{0U}, m_evalSp{0U};
    ZMachinePagedStory* m_pagedStory{nullptr};
    bool m_loaded{false}, m_quit{false};
};

} // namespace gbx::apps::emulators
