/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestAppsGamesWave2C.cpp
 *
 * Unit tests for Wave 2C built-in games and deterministic game loop state.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/NativeGames/ArcadeGameEngine.hpp"
#include "gbx/Applications/Roguelike/DungeonEngine.hpp"

namespace
{

int Fail(const char* message) noexcept
{
    (void)std::fputs(message, stderr);
    (void)std::fputc('\n', stderr);
    return 1;
}

bool TestArcadeSnakeDeterminism() noexcept
{
    using namespace gbx::apps::native_games;
    ArcadeGameEngine a{};
    ArcadeGameEngine b{};
    a.Reset(ArcadeMode::Snake, 0xCAFEBABEU, false);
    b.Reset(ArcadeMode::Snake, 0xCAFEBABEU, false);
    if (a.FoodPosition() != b.FoodPosition() || a.SnakeLength() != 3U)
    {
        return false;
    }
    a.Start();
    b.Start();
    a.SetDirection(Direction::Left); // 180 reversal must be ignored
    a.StepTick();
    if (a.SnakeHead().x != static_cast<std::int16_t>(ArcadeGameEngine::kGridWidth / 2 + 1))
    {
        return false;
    }
    b.StepTick();
    if (a.SnakeHead() != b.SnakeHead())
    {
        return false;
    }
    a.TogglePause();
    const std::uint32_t pausedTicks = a.AdvanceMs(500U);
    if (pausedTicks != 0U || a.State() != PlayState::Paused)
    {
        return false;
    }
    a.TogglePause();
    if (a.AdvanceMs(360U) != 3U)
    {
        return false;
    }
    while (a.State() == PlayState::Running)
    {
        a.StepTick();
    }
    return a.State() == PlayState::GameOver;
}

bool TestArcadeWrapBreakoutRender() noexcept
{
    using namespace gbx::apps::native_games;
    ArcadeGameEngine game{};
    game.Reset(ArcadeMode::Snake, 42U, true);
    game.Start();
    for (int i = 0; i < 25; ++i)
    {
        game.StepTick();
    }
    if (game.State() != PlayState::Running)
    {
        return false;
    }
    std::array<std::uint16_t, 320U * 240U> fb{};
    if (!game.DrawToBuffer(fb, 320U, 240U).is_ok())
    {
        return false;
    }
    std::array<std::uint16_t, 16U> tiny{};
    if (game.DrawToBuffer(tiny, 4U, 4U).code() != gbx::foundation::StatusCode::BufferTooSmall)
    {
        return false;
    }

    game.Reset(ArcadeMode::Breakout, 77U, false);
    game.Start();
    const std::uint16_t startBricks = game.BricksRemaining();
    if (startBricks != static_cast<std::uint16_t>(ArcadeGameEngine::kBrickCount))
    {
        return false;
    }
    game.MovePaddle(-50);
    if (game.PaddleX() != 0)
    {
        return false;
    }
    for (int i = 0; i < 200 && game.State() == PlayState::Running; ++i)
    {
        if (game.BallX() > game.PaddleX() + 1)
        {
            game.MovePaddle(1);
        }
        else if (game.BallX() < game.PaddleX() + 1)
        {
            game.MovePaddle(-1);
        }
        game.StepTick();
    }
    if (!game.DrawToBuffer(fb, 320U, 240U).is_ok())
    {
        return false;
    }
    return game.Ticks() > 0U && game.BricksRemaining() <= startBricks &&
           game.HighScore() >= game.Score();
}

bool TestArcadeCheckpoint() noexcept
{
    using namespace gbx::apps::native_games;
    ArcadeGameEngine src{};
    src.Reset(ArcadeMode::Snake, 999U, true);
    src.Start();
    for (int i = 0; i < 8; ++i)
    {
        src.StepTick();
    }
    src.SetDirection(Direction::Up);
    src.StepTick();

    std::array<std::uint8_t, 1600U> buf{};
    const auto written = src.SaveCheckpoint(buf);
    if (!written.has_value())
    {
        return false;
    }
    const auto savedSpan = std::span<const std::uint8_t>{buf.data(), written.value()};
    ArcadeGameEngine dst{};
    if (!dst.RestoreCheckpoint(savedSpan).is_ok())
    {
        return false;
    }
    if (dst.SnakeHead() != src.SnakeHead() || dst.FoodPosition() != src.FoodPosition() ||
        dst.Ticks() != src.Ticks() || dst.HighScore() != src.HighScore())
    {
        return false;
    }

    // Corrupt a payload byte -> must fail cleanly
    buf[written.value() - 1U] ^= 0xFFU;
    if (dst.RestoreCheckpoint(savedSpan).is_ok())
    {
        return false;
    }
    // Truncated envelope -> must fail cleanly
    if (dst.RestoreCheckpoint(savedSpan.subspan(0U, 8U)).is_ok())
    {
        return false;
    }
    // Wrong magic -> must fail cleanly
    buf[0U] ^= 0x01U;
    return !dst.RestoreCheckpoint(savedSpan).is_ok();
}

bool TestRoguelikeCore() noexcept
{
    using namespace gbx::apps::roguelike;
    DungeonEngine d1{};
    DungeonEngine d2{};
    d1.NewGame(0x55AA1234U);
    d2.NewGame(0x55AA1234U);
    if (d1.RoomCount() < 2U || d1.PlayerX() != d2.PlayerX() || d1.PlayerY() != d2.PlayerY() ||
        d1.StairsX() != d2.StairsX() || d1.StairsY() != d2.StairsY())
    {
        return false;
    }
    // Symmetric LOS check over every pair around player
    for (std::int32_t dy = -4; dy <= 4; ++dy)
    {
        for (std::int32_t dx = -4; dx <= 4; ++dx)
        {
            const std::int32_t tx = static_cast<std::int32_t>(d1.PlayerX()) + dx;
            const std::int32_t ty = static_cast<std::int32_t>(d1.PlayerY()) + dy;
            if (tx >= 0 && tx < DungeonEngine::kMapWidth && ty >= 0 &&
                ty < DungeonEngine::kMapHeight)
            {
                if (d1.CheckLineOfSight(d1.PlayerX(), d1.PlayerY(), tx, ty) !=
                    d1.CheckLineOfSight(tx, ty, d1.PlayerX(), d1.PlayerY()))
                {
                    return false;
                }
            }
        }
    }
    if (!d1.IsVisible(d1.PlayerX(), d1.PlayerY()) || !d1.IsExplored(d1.PlayerX(), d1.PlayerY()))
    {
        return false;
    }
    if (!d1.StepTurn(MoveAction::Wait) || d1.Turns() != 1U || d1.LogCount() == 0U)
    {
        return false;
    }
    std::array<char, DungeonEngine::kMapWidth * DungeonEngine::kMapHeight> ascii{};
    if (!d1.RenderAscii(ascii, DungeonEngine::kMapWidth).is_ok())
    {
        return false;
    }
    const std::size_t pIdx =
        static_cast<std::size_t>(d1.PlayerY()) * DungeonEngine::kMapWidth + d1.PlayerX();
    if (ascii[pIdx] != '@')
    {
        return false;
    }
    // Cannot descend when not standing on stairs
    if (d1.DescendStairs())
    {
        return false;
    }
    return true;
}

bool TestRoguelikeCheckpoint() noexcept
{
    using namespace gbx::apps::roguelike;
    DungeonEngine src{};
    src.NewGame(123456U);
    (void)src.StepTurn(MoveAction::Wait);
    (void)src.StepTurn(MoveAction::North);

    std::array<std::uint8_t, 2200U> buf{};
    const auto written = src.SaveCheckpoint(buf);
    if (!written.has_value())
    {
        return false;
    }
    const auto savedSpan = std::span<const std::uint8_t>{buf.data(), written.value()};
    DungeonEngine dst{};
    if (!dst.RestoreCheckpoint(savedSpan).is_ok())
    {
        return false;
    }
    if (dst.Depth() != src.Depth() || dst.Turns() != src.Turns() ||
        dst.PlayerX() != src.PlayerX() || dst.PlayerY() != src.PlayerY() ||
        dst.StairsX() != src.StairsX() || dst.LivingEnemyCount() != src.LivingEnemyCount() ||
        dst.LogEntry(0U) != src.LogEntry(0U))
    {
        return false;
    }
    buf[written.value() - 1U] ^= 0x5AU;
    return !dst.RestoreCheckpoint(savedSpan).is_ok();
}

bool TestChip8Opcodes() noexcept
{
    using namespace gbx::apps::emulators;
    const auto cores = Chip8Vm::GetSupportedCores();
    if (cores.size() != 3U || !cores[0U].implemented || cores[1U].implemented)
    {
        return false;
    }

    Chip8Vm vm{};
    // Empty and oversized ROM rejection
    if (vm.LoadRom(std::span<const std::uint8_t>{}).is_ok())
    {
        return false;
    }
    std::array<std::uint8_t, Chip8Vm::kMaxRomBytes + 1U> bigRom{};
    if (vm.LoadRom(bigRom).is_ok())
    {
        return false;
    }

    // Program:
    // 0x200: 60 05   LD V0, 5
    // 0x202: 61 FA   LD V1, 250
    // 0x204: 80 14   ADD V0, V1 (V0=255 -> wait: 5+250=255, VF=0)
    // 0x206: 70 01   ADD V0, 1  (V0=0)
    // 0x208: 60 0A   LD V0, 10
    // 0x20A: 80 14   ADD V0, V1 (260 -> V0=4, VF=1)
    // 0x20C: 22 14   CALL 0x214
    // 0x20E: F0 15   LD DT, V0
    // 0x210: F0 18   LD ST, V0
    // 0x212: 12 12   JP 0x212 (halt loop)
    // 0x214: 62 02   LD V2, 2
    // 0x216: A2 1A   LD I, 0x21A (sprite row 0xC0)
    // 0x218: 00 EE   RET
    // 0x21A: C0 00   sprite bytes
    const std::array<std::uint8_t, 28U> rom{{
        0x60, 0x05, 0x61, 0xFA, 0x80, 0x14, 0x70, 0x01, 0x60, 0x0A, 0x80, 0x14, 0x22, 0x14,
        0xF0, 0x15, 0xF0, 0x18, 0x12, 0x12, 0x62, 0x02, 0xA2, 0x1A, 0x00, 0xEE, 0xC0, 0x00,
    }};
    if (!vm.LoadRom(rom).is_ok())
    {
        return false;
    }
    if (!vm.RunCycles(12U).is_ok())
    {
        return false;
    }
    if (vm.RegisterV(0U) != 4U || vm.RegisterV(0xFU) != 1U || vm.RegisterV(2U) != 2U ||
        vm.IndexRegister() != 0x21AU || vm.StackPointer() != 0U || vm.DelayTimer() != 4U ||
        vm.SoundTimer() != 4U || !vm.IsBeeping())
    {
        return false;
    }
    vm.TickTimers();
    vm.TickTimers();
    return vm.DelayTimer() == 2U && vm.SoundTimer() == 2U;
}

bool TestChip8SpriteCollisionCheckpoint() noexcept
{
    using namespace gbx::apps::emulators;
    Chip8Vm vm{};
    // Draw 1-byte sprite (0x80) at (2, 3) twice -> first sets pixel (VF=0), second clears (VF=1).
    const std::array<std::uint8_t, 12U> rom{{
        0x60,
        0x02,
        0x61,
        0x03,
        0xA2,
        0x0A,
        0xD0,
        0x11,
        0xD0,
        0x11,
        0x80,
        0x00,
    }};
    if (!vm.LoadRom(rom).is_ok() || !vm.RunCycles(4U).is_ok())
    {
        return false;
    }
    if (!vm.GetPixel(2U, 3U) || vm.RegisterV(0xFU) != 0U)
    {
        return false;
    }

    // Save checkpoint mid-execution before second draw
    std::array<std::uint8_t, 4700U> buf{};
    const auto written = vm.SaveCheckpoint(buf);
    if (!written.has_value())
    {
        return false;
    }
    const auto savedSpan = std::span<const std::uint8_t>{buf.data(), written.value()};
    Chip8Vm restored{};
    if (!restored.RestoreCheckpoint(savedSpan).is_ok())
    {
        return false;
    }
    if (!restored.GetPixel(2U, 3U) || restored.ProgramCounter() != vm.ProgramCounter())
    {
        return false;
    }
    if (!restored.StepCycle().is_ok())
    {
        return false;
    }
    if (restored.GetPixel(2U, 3U) || restored.RegisterV(0xFU) != 1U)
    {
        return false;
    }

    // Verify corrupted checkpoint rejected without overwriting state
    buf[written.value() - 10U] ^= 0xFFU;
    return !restored.RestoreCheckpoint(savedSpan).is_ok();
}

} // namespace

int main()
{
    if (!TestArcadeSnakeDeterminism())
    {
        return Fail("TestArcadeSnakeDeterminism failed");
    }
    if (!TestArcadeWrapBreakoutRender())
    {
        return Fail("TestArcadeWrapBreakoutRender failed");
    }
    if (!TestArcadeCheckpoint())
    {
        return Fail("TestArcadeCheckpoint failed");
    }
    if (!TestRoguelikeCore())
    {
        return Fail("TestRoguelikeCore failed");
    }
    if (!TestRoguelikeCheckpoint())
    {
        return Fail("TestRoguelikeCheckpoint failed");
    }
    if (!TestChip8Opcodes())
    {
        return Fail("TestChip8Opcodes failed");
    }
    if (!TestChip8SpriteCollisionCheckpoint())
    {
        return Fail("TestChip8SpriteCollisionCheckpoint failed");
    }
    (void)std::puts("TestAppsGamesWave2C: PASS");
    return 0;
}
