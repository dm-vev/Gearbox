/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestEmulatorsSuite.cpp
 *
 * Unit tests for Chip-8, Game Boy, and NES emulator core execution.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/Emulators/GameBoyVm.hpp"
#include "gbx/Applications/Emulators/NesVm.hpp"
#include "gbx/Applications/Emulators/ZMachineVm.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace
{
using gbx::apps::emulators::Chip8Vm;
using gbx::apps::emulators::GameBoyButton;
using gbx::apps::emulators::GameBoyMbcCartridge;
using gbx::apps::emulators::GameBoyVm;
using gbx::apps::emulators::IEmulatorAudioSink;
using gbx::apps::emulators::NesBankedCartridge;
using gbx::apps::emulators::NesButton;
using gbx::apps::emulators::NesVm;
using gbx::apps::emulators::ZMachinePagedStory;
using gbx::apps::emulators::ZMachineVm;
using gbx::foundation::CheckpointHeader;
using gbx::foundation::StatusCode;

static GameBoyVm g_gb{};
static GameBoyVm g_gb2{};
static NesVm g_nes{};
static NesVm g_nes2{};
static ZMachineVm g_zm{};
static ZMachineVm g_zm2{};
static std::array<std::uint8_t, 65536U> g_rom{};
static std::array<std::uint8_t, 131072U> g_ckpt{};
static std::array<std::uint16_t, 320U * 240U> g_fb{};
static std::array<std::uint8_t, 131072U> g_bigGb{};
static std::array<std::uint8_t, 8192U> g_gbSram{};
static std::array<std::uint8_t, 16U + 65536U> g_bigNes{};
static std::array<std::uint8_t, 24576U> g_bigZm{};

bool Check(bool cond, const char* msg) noexcept
{
    if (!cond)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL: %s\n", msg));
    }
    return cond;
}

void ResealHeader(std::span<std::uint8_t> env, std::uint32_t magic, std::uint32_t ver) noexcept
{
    const auto payload = env.subspan(CheckpointHeader::kEncodedBytes);
    const std::uint32_t crc = gbx::foundation::Crc32::Compute(payload);
    gbx::foundation::BinaryWriter w{env.subspan(0U, CheckpointHeader::kEncodedBytes)};
    static_cast<void>(w.WriteU32(magic));
    static_cast<void>(w.WriteU32(ver));
    static_cast<void>(w.WriteU32(static_cast<std::uint32_t>(payload.size())));
    static_cast<void>(w.WriteU32(crc));
}

bool TestGameBoyCpuBankingJoypad() noexcept
{
    g_rom.fill(0U);
    constexpr std::uint8_t kProg[] = {
        0x21U, 0x00U, 0xC0U, // LD HL, 0xC000
        0x3EU, 0x05U,        // LD A, 0x05
        0xC6U, 0x07U,        // ADD A, 0x07 -> 0x0C
        0x22U,               // LDI (HL), A
        0xD6U, 0x0CU,        // SUB 0x0C -> 0, Z=1
        0x28U, 0x02U,        // JR Z, +2
        0x3EU, 0x99U,        // LD A, 0x99 (skipped)
        0x3EU, 0x2AU,        // LD A, 0x2A
        0xCDU, 0x30U, 0x01U, // CALL 0x0130
        0xE0U, 0x80U,        // LDH (0x80), A
        0x76U,               // HALT
    };
    constexpr std::uint8_t kSub[] = {
        0x06U, 0x55U, // LD B, 0x55
        0xCBU, 0xD8U, // SET 3, B -> 0x5D
        0xC9U,        // RET
    };
    std::memcpy(g_rom.data() + 0x0100U, kProg, sizeof(kProg));
    std::memcpy(g_rom.data() + 0x0130U, kSub, sizeof(kSub));
    g_rom[0x8000U] = 0xABU; // Bank 2 byte at 0x4000

    bool ok = Check(g_gb.LoadRom(g_rom).is_ok(), "gb load 64KB rom");
    ok = ok && Check(g_gb.RunSteps(32U).is_ok(), "gb run steps");
    ok = ok && Check(g_gb.IsHalted(), "gb halted");
    ok = ok && Check(g_gb.RegA() == 0x2AU, "gb reg A == 0x2A");
    ok = ok && Check(g_gb.RegB() == 0x5DU, "gb CB SET 3,B == 0x5D");
    ok = ok && Check(g_gb.RegHl() == 0xC001U, "gb HL incremented");
    ok = ok && Check(g_gb.ReadByte(0xC000U) == 0x0CU, "gb WRAM write");
    ok = ok && Check(g_gb.ReadByte(0xFF80U) == 0x2AU, "gb HRAM LDH write");
    ok = ok && Check(g_gb.StepCount() > 5U, "gb step count > 5");

    g_gb.WriteByte(0x2000U, 2U);
    ok = ok && Check(g_gb.ActiveRomBank() == 2U, "gb bank switched to 2");
    ok = ok && Check(g_gb.ReadByte(0x4000U) == 0xABU, "gb read from bank 2");

    g_gb.SetButton(GameBoyButton::Right, true);
    g_gb.SetButton(GameBoyButton::A, true);
    g_gb.WriteByte(0xFF00U, 0x20U); // select d-pad
    ok = ok && Check((g_gb.ReadByte(0xFF00U) & 0x0FU) == 0x0EU, "gb d-pad Right active-low");
    g_gb.WriteByte(0xFF00U, 0x10U); // select action buttons
    ok = ok && Check((g_gb.ReadByte(0xFF00U) & 0x0FU) == 0x0EU, "gb button A active-low");
    return ok;
}

bool TestGameBoyRenderState() noexcept
{
    // Tile 1 at 0x8010 with mixed 2-bitplane shades
    g_gb.WriteByte(0x8010U, 0xAAU);
    g_gb.WriteByte(0x8011U, 0xCCU);
    g_gb.WriteByte(0x9800U, 1U);
    std::array<std::uint16_t, 16U> tiny{};
    bool ok = Check(g_gb.RenderRgb565(tiny).code() == StatusCode::BufferTooSmall, "gb small fb");
    ok = ok && Check(g_gb.RenderRgb565(g_fb).is_ok(), "gb render 320x240");
    bool diff = false;
    for (std::size_t i = 1U; i < 16U; ++i)
    {
        diff = diff || (g_fb[i] != g_fb[0U]);
    }
    ok = ok && Check(diff, "gb rendered multi-shade tile");

    const auto sz = g_gb.SaveCheckpoint(g_ckpt);
    ok = ok && Check(sz.has_value(), "gb save ckpt");
    if (!ok)
    {
        return false;
    }
    const auto env = std::span<std::uint8_t>{g_ckpt.data(), sz.value()};
    ok = ok && Check(g_gb2.RestoreCheckpoint(env).is_ok(), "gb restore fresh");
    ok = ok && Check(g_gb2.RegA() == 0x2AU && g_gb2.RegB() == 0x5DU, "gb regs restored");
    ok = ok && Check(g_gb2.ActiveRomBank() == 2U, "gb bank restored");
    ok = ok && Check(g_gb2.ReadByte(0xC000U) == 0x0CU, "gb WRAM restored");

    const std::uint8_t savedA = g_gb2.RegA();
    env[CheckpointHeader::kEncodedBytes + 20U] ^= 0x55U;
    ok = ok &&
         Check(g_gb2.RestoreCheckpoint(env).code() == StatusCode::ChecksumMismatch, "gb bad crc");
    ok = ok && Check(g_gb2.RegA() == savedA, "gb live untouched on bad crc");
    env[CheckpointHeader::kEncodedBytes + 20U] ^= 0x55U;

    env[0U] ^= 0xFFU;
    ok = ok && Check(g_gb2.RestoreCheckpoint(env).code() == StatusCode::InvalidPackageMagic,
                     "gb bad magic");
    env[0U] ^= 0xFFU;

    // Corrupt romSize > kMaxRomBytes with valid CRC
    env[CheckpointHeader::kEncodedBytes + 3U] = 0x10U;
    ResealHeader(env, GameBoyVm::kCheckpointMagic, GameBoyVm::kCheckpointSchemaVersion);
    ok = ok &&
         Check(g_gb2.RestoreCheckpoint(env).code() == StatusCode::CheckpointCorrupt, "gb bad hdr");
    ok = ok && Check(g_gb2.RegA() == savedA, "gb live untouched on bad hdr");
    return ok;
}

bool TestNesCpuControllerRenderCheckpoint() noexcept
{
    std::array<std::uint8_t, 16384U> prg{};
    std::array<std::uint8_t, 8192U> chr{};
    constexpr std::uint8_t kProg[] = {
        0x18U,               // CLC
        0xA9U, 0x0AU,        // LDA #$0A
        0x69U, 0x05U,        // ADC #$05 -> 0x0F
        0x85U, 0x10U,        // STA $10
        0xAAU,               // TAX
        0xE8U,               // INX -> 0x10
        0x20U, 0x20U, 0x80U, // JSR $8020
        0x48U,               // PHA
        0xA9U, 0x00U,        // LDA #$00
        0x68U,               // PLA -> 0x0F
        0xC9U, 0x0FU,        // CMP #$0F
        0xF0U, 0x02U,        // BEQ +2
        0xA9U, 0xEEU,        // LDA #$EE (skipped)
        0x00U,               // BRK
    };
    constexpr std::uint8_t kSub[] = {
        0xA0U, 0x03U, // LDY #$03
        0x88U,        // DEY
        0xD0U, 0xFDU, // BNE -3
        0x60U,        // RTS
    };
    std::memcpy(prg.data(), kProg, sizeof(kProg));
    std::memcpy(prg.data() + 0x20U, kSub, sizeof(kSub));
    prg[0x3FFCU] = 0x00U;
    prg[0x3FFDU] = 0x80U;
    chr[16U] = 0xFFU; // tile 1 row 0 plane 0 = all 1s

    bool ok = Check(g_nes.LoadPrgChr(prg, chr).is_ok(), "nes load prg/chr");
    ok = ok && Check(g_nes.RunSteps(32U).is_ok(), "nes run steps");
    ok = ok && Check(g_nes.IsHalted(), "nes halted on BRK");
    ok = ok && Check(g_nes.RegA() == 0x0FU, "nes A == 0x0F");
    ok = ok && Check(g_nes.RegX() == 0x10U, "nes X == 0x10");
    ok = ok && Check(g_nes.RegY() == 0x00U, "nes Y == 0x00");
    ok = ok && Check(g_nes.PeekByte(0x0010U) == 0x0FU, "nes RAM write");
    ok = ok && Check(g_nes.PeekByte(0x0810U) == 0x0FU, "nes RAM mirror");

    g_nes.SetButton(NesButton::A, true);
    g_nes.SetButton(NesButton::Start, true);
    g_nes.WriteByte(0x4016U, 1U);
    g_nes.WriteByte(0x4016U, 0U);
    ok = ok && Check(g_nes.ReadByte(0x4016U) == 1U, "nes joy1 A=1");
    ok = ok && Check(g_nes.ReadByte(0x4016U) == 0U, "nes joy1 B=0");
    ok = ok && Check(g_nes.ReadByte(0x4016U) == 0U, "nes joy1 Select=0");
    ok = ok && Check(g_nes.ReadByte(0x4016U) == 1U, "nes joy1 Start=1");

    g_nes.WritePalette(0U, 0x0FU);
    g_nes.WritePalette(1U, 0x30U);
    g_nes.WriteNametable(0U, 1U);
    ok = ok && Check(g_nes.RenderRgb565(g_fb).is_ok(), "nes render 320x240");
    ok = ok && Check(g_fb[0U] == 0U && g_fb[319U] == 0U, "nes side borders black");
    ok = ok && Check(g_fb[32U] == 0xFFFFU, "nes active pixel palette 0x30 white");

    const auto sz = g_nes.SaveCheckpoint(g_ckpt);
    ok = ok && Check(sz.has_value(), "nes save ckpt");
    if (!ok)
    {
        return false;
    }
    const auto env = std::span<std::uint8_t>{g_ckpt.data(), sz.value()};
    ok = ok && Check(g_nes2.RestoreCheckpoint(env).is_ok(), "nes restore fresh");
    ok = ok && Check(g_nes2.RegA() == 0x0FU && g_nes2.RegX() == 0x10U, "nes regs restored");
    ok = ok && Check(g_nes2.PeekByte(0x0010U) == 0x0FU, "nes RAM restored");
    env[CheckpointHeader::kEncodedBytes + 12U] ^= 0xFFU;
    ok = ok &&
         Check(g_nes2.RestoreCheckpoint(env).code() == StatusCode::ChecksumMismatch, "nes bad crc");
    ok = ok && Check(g_nes2.RegA() == 0x0FU, "nes live untouched on bad crc");
    return ok;
}

void BuildZMachineStory(std::array<std::uint8_t, 256U>& story) noexcept
{
    story.fill(0U);
    story[0U] = 3U; // Version 3
    story[5U] = 0xC0U;
    story[7U] = 0x40U;  // initial PC = 0x0040
    story[9U] = 0xE0U;  // dict
    story[13U] = 0xA0U; // globals = 0x00A0
    story[15U] = 0xB0U; // static mem

    std::size_t p = 0x0040U;
    // print "Hi!" -> (4<<10)|(13<<5)|14 = 0x11AE, 0x8000|(5<<10)|(20<<5)|5 = 0x9685
    story[p++] = 0xB2U;
    story[p++] = 0x11U;
    story[p++] = 0xAEU;
    story[p++] = 0x96U;
    story[p++] = 0x85U;
    story[p++] = 0xBBU; // new_line
    story[p++] = 0xE0U; // call packed 0x40 (byte 0x80) with arg 6 -> global 0
    story[p++] = 0x5FU;
    story[p++] = 0x40U;
    story[p++] = 0x06U;
    story[p++] = 0x10U;
    story[p++] = 0xE6U; // print_num global 0
    story[p++] = 0xBFU;
    story[p++] = 0x10U;
    story[p++] = 0x0DU; // store global 1 = 100
    story[p++] = 0x11U;
    story[p++] = 0x64U;
    story[p++] = 0x95U; // inc global 1 -> 101
    story[p++] = 0x11U;
    story[p++] = 0xE8U; // push global 1
    story[p++] = 0xBFU;
    story[p++] = 0x11U;
    story[p++] = 0xE9U; // pull global 2
    story[p++] = 0x7FU;
    story[p++] = 0x12U;
    story[p++] = 0xBAU; // quit

    std::size_t r = 0x0080U;
    story[r++] = 0x01U; // 1 local
    story[r++] = 0x00U;
    story[r++] = 0x00U;
    story[r++] = 0x56U; // mul local1, 7 -> local1
    story[r++] = 0x01U;
    story[r++] = 0x07U;
    story[r++] = 0x01U;
    story[r++] = 0xABU; // ret local1
    story[r++] = 0x01U;
}

bool TestZMachineExecTranscript() noexcept
{
    std::array<std::uint8_t, 256U> story{};
    BuildZMachineStory(story);
    bool ok = Check(g_zm.LoadStory(story).is_ok(), "zm load story");
    ok = ok && Check(g_zm.Version() == 3U && g_zm.GlobalsBase() == 0x00A0U, "zm header");
    ok = ok && Check(g_zm.RunSteps(32U).is_ok(), "zm run steps");
    ok = ok && Check(g_zm.HasQuit(), "zm quit reached");
    ok = ok && Check(g_zm.ReadGlobal(0U) == 42U, "zm call/mul/ret == 42");
    ok =
        ok && Check(g_zm.ReadGlobal(1U) == 101U && g_zm.ReadGlobal(2U) == 101U, "zm inc/push/pull");
    std::array<char, 64U> text{};
    const std::size_t len = g_zm.CopyTranscript(text);
    ok = ok && Check(std::string_view{text.data(), len} == "Hi!\n42", "zm transcript == Hi!\\n42");
    // Verify division by zero is rejected cleanly.
    story[0x40U] = 0x17U; // 2OP div small(10), small(0) -> global 0
    story[0x41U] = 0x0AU;
    story[0x42U] = 0x00U;
    story[0x43U] = 0x10U;
    ok = ok && Check(g_zm2.LoadStory(story).is_ok(), "zm load div0");
    ok = ok && Check(g_zm2.StepInstruction().code() == StatusCode::OutOfRange, "zm div0 rejected");
    return ok;
}

bool TestZMachineCheckpoint() noexcept
{
    const auto sz = g_zm.SaveCheckpoint(g_ckpt);
    bool ok = Check(sz.has_value(), "zm save ckpt");
    if (!ok)
    {
        return false;
    }
    const auto env = std::span<std::uint8_t>{g_ckpt.data(), sz.value()};
    ok = ok && Check(g_zm2.RestoreCheckpoint(env).is_ok(), "zm restore fresh");
    std::array<char, 64U> text2{};
    const std::size_t len2 = g_zm2.CopyTranscript(text2);
    ok = ok && Check(std::string_view{text2.data(), len2} == "Hi!\n42", "zm transcript restored");
    ok = ok && Check(g_zm2.ReadGlobal(0U) == 42U && g_zm2.HasQuit(), "zm state restored");

    env[CheckpointHeader::kEncodedBytes + 40U] ^= 0x5AU;
    ok = ok &&
         Check(g_zm2.RestoreCheckpoint(env).code() == StatusCode::ChecksumMismatch, "zm bad crc");
    ok = ok && Check(g_zm2.ReadGlobal(0U) == 42U, "zm live untouched on bad crc");
    env[CheckpointHeader::kEncodedBytes + 40U] ^= 0x5AU;
    env[CheckpointHeader::kEncodedBytes + 33U] = 99U; // fd > kMaxFrames
    ResealHeader(env, ZMachineVm::kCheckpointMagic, ZMachineVm::kCheckpointSchemaVersion);
    ok = ok &&
         Check(g_zm2.RestoreCheckpoint(env).code() == StatusCode::CheckpointCorrupt, "zm bad fd");
    ok = ok && Check(g_zm2.ReadGlobal(0U) == 42U, "zm live untouched on bad fd");
    return ok;
}

struct TestAudioSink final : IEmulatorAudioSink
{
    std::size_t samples{0U};
    std::size_t nonZero{0U};
    gbx::foundation::Status SubmitPcmSamples(std::span<const std::int16_t> pcm,
                                             std::uint32_t) noexcept override
    {
        samples += pcm.size();
        for (const std::int16_t s : pcm)
        {
            nonZero += (s != 0) ? 1U : 0U;
        }
        return gbx::foundation::Status::ok();
    }
};

bool TestCartridgeMappers() noexcept
{
    TestAudioSink sink{};
    g_bigGb.fill(0U), g_gbSram.fill(0U);
    g_bigGb[0x147U] = 0x01U, g_bigGb[5U * 16384U] = 0x5AU;
    GameBoyMbcCartridge mbc{};
    bool ok = Check(mbc.Mount(g_bigGb, g_gbSram).is_ok(), "mbc1 mount 128KB");
    g_gb.AttachMbcCartridge(&mbc), g_gb.AttachAudioSink(&sink);
    g_gb.WriteByte(0x2000U, 5U);
    ok = ok && Check(g_gb.ActiveRomBank() == 5U && g_gb.ReadByte(0x4000U) == 0x5AU, "gb >64KB bk5");
    g_gb.WriteByte(0x0000U, 0x0AU), g_gb.WriteByte(0xA000U, 0x3CU);
    ok = ok && Check(g_gb.ReadByte(0xA000U) == 0x3CU, "gb eram rw");
    g_gb.WriteByte(0xFF26U, 0x80U), g_gb.WriteByte(0xFF11U, 0x80U);
    g_gb.WriteByte(0xFF12U, 0xF0U), g_gb.WriteByte(0xFF13U, 0x00U);
    g_gb.WriteByte(0xFF14U, 0x86U);
    ok = ok && Check(g_gb.SynthesizeAudioFrame(16000U).is_ok() && sink.nonZero > 0U, "gb apu pcm");
    g_gb.AttachMbcCartridge(nullptr);

    g_bigNes.fill(0U);
    std::memcpy(g_bigNes.data(), "NES\x1A", 4U);
    g_bigNes[4] = 4U, g_bigNes[5] = 0U, g_bigNes[6] = 0x10U, g_bigNes[16U + 2U * 16384U] = 0x77U;
    NesBankedCartridge nesCart{};
    ok = ok && Check(nesCart.MountInes(g_bigNes).is_ok() && nesCart.HasChrRam(), "nes mmc1 chrram");
    g_nes.AttachBankedCartridge(&nesCart), g_nes.AttachAudioSink(&sink);
    for (int i = 0; i < 5; ++i)
    {
        g_nes.WriteByte(0xE000U, static_cast<std::uint8_t>((2U >> i) & 1U));
    }
    ok = ok && Check(g_nes.ReadByte(0x8000U) == 0x77U, "nes mmc1 prg bk2");
    g_nes.WriteByte(0x2006U, 0x00U), g_nes.WriteByte(0x2006U, 0x10U),
        g_nes.WriteByte(0x2007U, 0xA5U);
    ok = ok && Check(nesCart.ReadChr(0x0010U) == 0xA5U, "nes chrram write");
    const std::size_t beforeNes = sink.samples;
    g_nes.WriteByte(0x4015U, 0x01U), g_nes.WriteByte(0x4000U, 0xBFU);
    g_nes.WriteByte(0x4002U, 0xFDU), g_nes.WriteByte(0x4003U, 0x00U);
    ok = ok && Check(g_nes.SynthesizeAudioFrame(16000U).is_ok() && sink.samples > beforeNes,
                     "nes apu pcm");
    g_nes.AttachBankedCartridge(nullptr), g_nes.WriteNametable(0U, 0x42U);
    g_nes.WriteByte(0x2006U, 0x20U), g_nes.WriteByte(0x2006U, 0x00U);
    static_cast<void>(g_nes.ReadByte(0x2007U));
    return ok && Check(g_nes.ReadByte(0x2007U) == 0x42U, "nes $2007 nt safe");
}

bool TestPagedZmChip8Audio() noexcept
{
    g_bigZm.fill(0U);
    g_bigZm[0U] = 3U, g_bigZm[6U] = 0x48U, g_bigZm[13U] = 0xA0U, g_bigZm[14U] = 0x01U;
    g_bigZm[0x4800U] = 0xBBU, g_bigZm[0x4801U] = 0xBAU, g_bigZm[0x5000U] = 0xC3U;
    ZMachinePagedStory paged{};
    bool ok = Check(paged.Mount(g_bigZm).is_ok(), "zm mount 24KB");
    g_zm.AttachPagedStory(&paged);
    ok = ok && Check(g_zm.ReadMemoryByte(0x5000U) == 0xC3U, "zm read >16KB");
    ok = ok && Check(g_zm.RunSteps(8U).is_ok() && g_zm.HasQuit(), "zm exec >16KB");
    g_zm.AttachPagedStory(nullptr);
    ok = ok && Check(!g_zm.IsRunning() && g_zm.ReadMemoryByte(0x5000U) == 0U, "zm detach clears");
    TestAudioSink sink{};
    Chip8Vm c8{};
    constexpr std::uint8_t kC8Beep[] = {0x60U, 0x02U, 0xF0U, 0x18U};
    c8.AttachAudioSink(&sink);
    ok = ok && Check(c8.LoadRom(kC8Beep).is_ok() && c8.RunCycles(2U).is_ok(), "c8 beep rom");
    const std::size_t b0 = sink.samples;
    c8.TickTimers(16000U), c8.TickTimers(16000U);
    const std::size_t b1 = sink.samples;
    c8.TickTimers(16000U);
    return ok &&
           Check(b1 > b0 && c8.SoundTimer() == 0U && sink.samples == b1, "c8 buzzer pcm and mute");
}
} // namespace

int main()
{
    bool ok = TestGameBoyCpuBankingJoypad() && TestGameBoyRenderState() &&
              TestNesCpuControllerRenderCheckpoint() && TestZMachineExecTranscript() &&
              TestZMachineCheckpoint() && TestCartridgeMappers() && TestPagedZmChip8Audio();
    if (!ok)
    {
        return 1;
    }
    static_cast<void>(std::printf("TestEmulatorsSuite: PASS\n"));
    return 0;
}
