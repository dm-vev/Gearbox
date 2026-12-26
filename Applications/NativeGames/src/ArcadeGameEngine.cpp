/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   ArcadeGameEngine.cpp
 *
 * Fixed-tick Snake/Breakout simulation steps, RGB565 software renderer, and
 * atomic checkpoint save/restore for `ArcadeGameEngine`.
 */

#include "gbx/Applications/NativeGames/ArcadeGameEngine.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::native_games
{
namespace
{
constexpr std::uint16_t kColorBg = 0x0841U;
constexpr std::uint16_t kColorSnakeHead = 0x07E0U;
constexpr std::uint16_t kColorSnakeBody = 0x0520U;
constexpr std::uint16_t kColorFood = 0xF800U;
constexpr std::uint16_t kColorPaddle = 0xFFFFU;
constexpr std::uint16_t kColorBall = 0xFFE0U;
constexpr std::uint16_t kColorBrick = 0xFD20U;

void FillRect(std::span<std::uint16_t> buf, std::uint16_t w, std::uint16_t h, std::uint16_t x0,
              std::uint16_t y0, std::uint16_t rw, std::uint16_t rh, std::uint16_t color) noexcept
{
    const auto x1 = static_cast<std::uint16_t>((x0 + rw > w) ? w : x0 + rw);
    const auto y1 = static_cast<std::uint16_t>((y0 + rh > h) ? h : y0 + rh);
    for (std::uint16_t y = y0; y < y1; ++y)
    {
        for (std::uint16_t x = x0; x < x1; ++x)
        {
            buf[static_cast<std::size_t>(y) * w + x] = color;
        }
    }
}

[[nodiscard]] bool ValidPoint(GridPoint p) noexcept
{
    return p.x >= 0 && p.x < ArcadeGameEngine::kGridWidth && p.y >= 0 &&
           p.y < ArcadeGameEngine::kGridHeight;
}
} // namespace

void ArcadeGameEngine::StepTick() noexcept
{
    if (m_state == PlayState::Ready)
    {
        Start();
    }
    if (m_state != PlayState::Running)
    {
        return;
    }
    ++m_ticks;
    (m_mode == ArcadeMode::Snake) ? StepSnake() : StepBreakout();
}

void ArcadeGameEngine::StepSnake() noexcept
{
    if (m_snakeLength == 0U || m_snakeLength >= kMaxSnakeLength)
    {
        m_state = (m_snakeLength >= kMaxSnakeLength) ? PlayState::Won : PlayState::GameOver;
        return;
    }
    static constexpr std::array<GridPoint, 4U> kStep{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};
    m_direction = m_pendingDirection;
    const GridPoint d = kStep[static_cast<std::size_t>(m_direction)];
    GridPoint next{static_cast<std::int16_t>(m_snakeBody[0U].x + d.x),
                   static_cast<std::int16_t>(m_snakeBody[0U].y + d.y)};
    if (m_wrapWalls)
    {
        next = {static_cast<std::int16_t>((next.x + kGridWidth) % kGridWidth),
                static_cast<std::int16_t>((next.y + kGridHeight) % kGridHeight)};
    }
    else if (!ValidPoint(next))
    {
        m_state = PlayState::GameOver;
        return;
    }
    const bool ate = (next == m_food);
    const std::size_t limit = static_cast<std::size_t>(m_snakeLength) - (ate ? 0U : 1U);
    for (std::size_t i = 0U; i < limit; ++i)
    {
        if (m_snakeBody[i] == next)
        {
            m_state = PlayState::GameOver;
            return;
        }
    }
    for (std::size_t i = limit; i > 0U; --i)
    {
        m_snakeBody[i] = m_snakeBody[i - 1U];
    }
    m_snakeBody[0U] = next;
    if (!ate)
    {
        return;
    }
    m_snakeLength = (m_snakeLength < kMaxSnakeLength)
                        ? static_cast<std::uint16_t>(m_snakeLength + 1U)
                        : m_snakeLength;
    m_score += 10U;
    UpdateHighScore();
    m_state = (m_snakeLength == kMaxSnakeLength) ? PlayState::Won : m_state;
    if (m_state == PlayState::Running)
    {
        SpawnFood();
    }
}

void ArcadeGameEngine::StepBreakout() noexcept
{
    auto nx = static_cast<std::int16_t>(m_ballX + m_ballVx);
    auto ny = static_cast<std::int16_t>(m_ballY + m_ballVy);
    m_ballVx = (nx < 0 || nx >= kGridWidth) ? static_cast<std::int16_t>(-m_ballVx) : m_ballVx;
    m_ballVy = (ny < 0) ? static_cast<std::int16_t>(-m_ballVy) : m_ballVy;
    nx = static_cast<std::int16_t>(m_ballX + m_ballVx);
    ny = static_cast<std::int16_t>(m_ballY + m_ballVy);
    if (ny >= 1 && ny < (1 + kBrickRows) && nx >= 0 && nx < kGridWidth)
    {
        const std::size_t idx = static_cast<std::size_t>(ny - 1) * kBrickCols + (nx / 2);
        if (m_bricks[idx] != 0U)
        {
            m_bricks[idx] = 0U;
            m_ballVy = static_cast<std::int16_t>(-m_ballVy);
            m_score += 15U;
            UpdateHighScore();
            m_state = (BricksRemaining() == 0U) ? PlayState::Won : m_state;
            ny = static_cast<std::int16_t>(m_ballY + m_ballVy);
            if (ny < 0)
            {
                m_ballVy = static_cast<std::int16_t>(-m_ballVy);
                ny = 0;
            }
        }
    }
    if (ny == (kGridHeight - 1) && nx >= m_paddleX && nx < (m_paddleX + m_paddleWidth))
    {
        m_ballVy = -1;
        m_ballVx = (nx < (m_paddleX + (m_paddleWidth / 2))) ? -1 : 1;
        ny = static_cast<std::int16_t>(kGridHeight - 2);
    }
    else if (ny >= kGridHeight)
    {
        m_lives = (m_lives > 0U) ? static_cast<std::uint8_t>(m_lives - 1U) : 0U;
        m_state = (m_lives == 0U) ? PlayState::GameOver : m_state;
        m_ballX = static_cast<std::int16_t>(m_paddleX + (m_paddleWidth / 2));
        m_ballY = static_cast<std::int16_t>(kGridHeight - 2);
        m_ballVx = 1;
        m_ballVy = -1;
        return;
    }
    m_ballX = nx;
    m_ballY = ny;
}

void ArcadeGameEngine::SpawnFood() noexcept
{
    const auto cap = static_cast<std::uint32_t>(kMaxSnakeLength);
    const std::uint32_t start = NextRandom() % cap;
    for (std::uint32_t off = 0U; off < cap; ++off)
    {
        const std::uint32_t c = (start + off) % cap;
        const GridPoint p{static_cast<std::int16_t>(c % kGridWidth),
                          static_cast<std::int16_t>(c / kGridWidth)};
        if (!OccupiesSnake(p))
        {
            m_food = p;
            return;
        }
    }
}

foundation::Status ArcadeGameEngine::DrawToBuffer(std::span<std::uint16_t> rgb565Buffer,
                                                  std::uint16_t w, std::uint16_t h) const noexcept
{
    if (w < kGridWidth || h < kGridHeight || rgb565Buffer.size() < static_cast<std::size_t>(w) * h)
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    FillRect(rgb565Buffer, w, h, 0U, 0U, w, h, kColorBg);
    (m_mode == ArcadeMode::Snake) ? DrawSnake(rgb565Buffer, w, h)
                                  : DrawBreakout(rgb565Buffer, w, h);
    return foundation::Status::ok();
}

void ArcadeGameEngine::DrawSnake(std::span<std::uint16_t> buf, std::uint16_t w,
                                 std::uint16_t h) const noexcept
{
    const auto cw = static_cast<std::uint16_t>(w / kGridWidth);
    const auto ch = static_cast<std::uint16_t>(h / kGridHeight);
    FillRect(buf, w, h, static_cast<std::uint16_t>(m_food.x * cw),
             static_cast<std::uint16_t>(m_food.y * ch), cw, ch, kColorFood);
    for (std::size_t i = m_snakeLength; i > 0U; --i)
    {
        const GridPoint s = m_snakeBody[i - 1U];
        FillRect(buf, w, h, static_cast<std::uint16_t>(s.x * cw),
                 static_cast<std::uint16_t>(s.y * ch), cw, ch,
                 (i == 1U) ? kColorSnakeHead : kColorSnakeBody);
    }
}

void ArcadeGameEngine::DrawBreakout(std::span<std::uint16_t> buf, std::uint16_t w,
                                    std::uint16_t h) const noexcept
{
    const auto cw = static_cast<std::uint16_t>(w / kGridWidth);
    const auto ch = static_cast<std::uint16_t>(h / kGridHeight);
    for (std::int16_t r = 0; r < kBrickRows; ++r)
    {
        for (std::int16_t c = 0; c < kBrickCols; ++c)
        {
            if (m_bricks[static_cast<std::size_t>(r) * static_cast<std::size_t>(kBrickCols) +
                         static_cast<std::size_t>(c)] != 0U)
            {
                FillRect(buf, w, h, static_cast<std::uint16_t>(c * 2 * cw),
                         static_cast<std::uint16_t>((r + 1) * ch),
                         static_cast<std::uint16_t>(cw * 2 - 1),
                         static_cast<std::uint16_t>(ch > 1U ? ch - 1U : 1U), kColorBrick);
            }
        }
    }
    FillRect(buf, w, h, static_cast<std::uint16_t>(m_paddleX * cw),
             static_cast<std::uint16_t>((kGridHeight - 1) * ch),
             static_cast<std::uint16_t>(m_paddleWidth * cw), ch, kColorPaddle);
    if (ValidPoint({m_ballX, m_ballY}))
    {
        FillRect(buf, w, h, static_cast<std::uint16_t>(m_ballX * cw),
                 static_cast<std::uint16_t>(m_ballY * ch), cw, ch, kColorBall);
    }
}

foundation::Expected<std::size_t>
ArcadeGameEngine::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxCheckpointPayloadBytes> payload{};
    foundation::BinaryWriter w{payload};
    const std::array<std::uint8_t, 6U> f{
        {static_cast<std::uint8_t>(m_mode), static_cast<std::uint8_t>(m_state),
         static_cast<std::uint8_t>(m_direction), static_cast<std::uint8_t>(m_pendingDirection),
         static_cast<std::uint8_t>(m_wrapWalls ? 1U : 0U), m_lives}};
    const std::array<std::uint32_t, 6U> wd{
        {m_score, m_highScore, m_ticks, m_rngState, m_tickIntervalMs, m_accumulatorMs}};
    const std::array<std::int16_t, 8U> co{
        {m_food.x, m_food.y, m_paddleX, m_paddleWidth, m_ballX, m_ballY, m_ballVx, m_ballVy}};
    const auto snakeBytes =
        std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(m_snakeBody.data()),
                                      static_cast<std::size_t>(m_snakeLength) * sizeof(GridPoint)};
    bool ok =
        w.WriteBytes(f).is_ok() && w.WriteU16(m_snakeLength).is_ok() &&
        w.WriteBytes({reinterpret_cast<const std::uint8_t*>(wd.data()), sizeof(wd)}).is_ok() &&
        w.WriteBytes({reinterpret_cast<const std::uint8_t*>(co.data()), sizeof(co)}).is_ok() &&
        w.WriteBytes(snakeBytes).is_ok() && w.WriteBytes(m_bricks).is_ok();
    return ok ? foundation::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                                     w.WrittenSpan(), destination)
              : foundation::unexpected(w.GetStatus());
}

foundation::Status
ArcadeGameEngine::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto pl = foundation::CheckpointEnvelope::Verify(kCheckpointMagic,
                                                           kCheckpointSchemaVersion, envelope);
    if (!pl.has_value())
    {
        return pl.error();
    }
    foundation::BinaryReader r{pl.value()};
    std::array<std::uint8_t, 6U> f{};
    std::array<std::uint32_t, 6U> wd{};
    std::array<std::int16_t, 8U> co{};
    const bool hOk = r.ReadBytes(f).is_ok();
    const auto len = r.ReadU16();
    const bool bOk =
        hOk && len.has_value() && len.value() <= kMaxSnakeLength &&
        r.ReadBytes({reinterpret_cast<std::uint8_t*>(wd.data()), sizeof(wd)}).is_ok() &&
        r.ReadBytes({reinterpret_cast<std::uint8_t*>(co.data()), sizeof(co)}).is_ok();
    if (!bOk || f[0U] > 1U || f[1U] > 4U || f[2U] > 3U || f[3U] > 3U || wd[3U] == 0U ||
        wd[4U] == 0U ||
        (f[0U] == 0U && (len.value() == 0U || (f[1U] == 1U && len.value() >= kMaxSnakeLength))) ||
        co[3U] <= 0 || co[3U] > kGridWidth)
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    // Validate and decode into a staging instance before overwriting live game state.
    ArcadeGameEngine t{};
    t.m_snakeLength = len.value();
    const std::span<std::uint8_t> sBytes{reinterpret_cast<std::uint8_t*>(t.m_snakeBody.data()),
                                         static_cast<std::size_t>(t.m_snakeLength) *
                                             sizeof(GridPoint)};
    if (!r.ReadBytes(sBytes).is_ok() || !r.ReadBytes(t.m_bricks).is_ok() || !r.IsAtEnd())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    for (std::size_t i = 0U; i < t.m_snakeLength; ++i)
    {
        if (!ValidPoint(t.m_snakeBody[i]))
        {
            return foundation::StatusCode::CheckpointCorrupt;
        }
    }
    t.m_mode = static_cast<ArcadeMode>(f[0U]);
    t.m_state = static_cast<PlayState>(f[1U]);
    t.m_direction = static_cast<Direction>(f[2U]);
    t.m_pendingDirection = static_cast<Direction>(f[3U]);
    t.m_wrapWalls = (f[4U] != 0U);
    t.m_lives = f[5U];
    t.m_score = wd[0U];
    t.m_highScore = wd[1U];
    t.m_ticks = wd[2U];
    t.m_rngState = wd[3U];
    t.m_tickIntervalMs = wd[4U];
    t.m_accumulatorMs = wd[5U];
    t.m_food = {co[0U], co[1U]};
    t.m_paddleX = co[2U];
    t.m_paddleWidth = co[3U];
    t.m_ballX = co[4U];
    t.m_ballY = co[5U];
    t.m_ballVx = co[6U];
    t.m_ballVy = co[7U];
    *this = t;
    return foundation::Status::ok();
}

bool ArcadeGameEngine::OccupiesSnake(GridPoint point) const noexcept
{
    for (std::size_t i = 0U; i < m_snakeLength; ++i)
    {
        if (m_snakeBody[i] == point)
        {
            return true;
        }
    }
    return false;
}

} // namespace gbx::apps::native_games
