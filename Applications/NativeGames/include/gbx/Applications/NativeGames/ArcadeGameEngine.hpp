#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::native_games
{

enum class ArcadeMode : std::uint8_t
{
    Snake = 0U,
    Breakout = 1U,
};

enum class PlayState : std::uint8_t
{
    Ready = 0U,
    Running = 1U,
    Paused = 2U,
    GameOver = 3U,
    Won = 4U,
};

enum class Direction : std::uint8_t
{
    Up = 0U,
    Right = 1U,
    Down = 2U,
    Left = 3U,
};

struct GridPoint
{
    std::int16_t x{0};
    std::int16_t y{0};

    [[nodiscard]] constexpr bool operator==(const GridPoint& other) const noexcept = default;
};

// Deterministic fixed-tick arcade engine supporting Snake and Breakout modes.
// Uses static storage only with RGB565 rendering and CRC-32 checkpointing.
class ArcadeGameEngine
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x47414D45U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::int16_t kGridWidth = 20;
    static constexpr std::int16_t kGridHeight = 15;
    static constexpr std::size_t kMaxSnakeLength =
        static_cast<std::size_t>(kGridWidth) * static_cast<std::size_t>(kGridHeight);
    static constexpr std::int16_t kBrickCols = 10;
    static constexpr std::int16_t kBrickRows = 4;
    static constexpr std::size_t kBrickCount =
        static_cast<std::size_t>(kBrickCols) * static_cast<std::size_t>(kBrickRows);
    static constexpr std::uint32_t kDefaultTickIntervalMs = 120U;
    static constexpr std::uint8_t kDefaultLives = 3U;
    static constexpr std::size_t kMaxCheckpointPayloadBytes = 1408U;

    ArcadeGameEngine() noexcept { Reset(ArcadeMode::Snake, 0x13579BDFU, false); }

    void Reset(ArcadeMode mode, std::uint32_t seed, bool wrapWalls = false) noexcept
    {
        m_mode = mode;
        m_state = PlayState::Ready;
        m_direction = m_pendingDirection = Direction::Right;
        m_wrapWalls = wrapWalls;
        m_lives = kDefaultLives;
        m_score = m_ticks = m_accumulatorMs = 0U;
        m_rngState = (seed == 0U) ? 0xA5A55A5AU : seed;
        m_snakeBody.fill({0, 0});
        m_bricks.fill(static_cast<std::uint8_t>(mode == ArcadeMode::Breakout ? 1U : 0U));
        if (mode == ArcadeMode::Snake)
        {
            const auto cx = static_cast<std::int16_t>(kGridWidth / 2);
            const auto cy = static_cast<std::int16_t>(kGridHeight / 2);
            m_snakeLength = 3U;
            m_snakeBody[0U] = {cx, cy};
            m_snakeBody[1U] = {static_cast<std::int16_t>(cx - 1), cy};
            m_snakeBody[2U] = {static_cast<std::int16_t>(cx - 2), cy};
            SpawnFood();
            return;
        }
        m_snakeLength = 0U;
        m_paddleWidth = 4;
        m_paddleX = static_cast<std::int16_t>((kGridWidth - m_paddleWidth) / 2);
        m_ballX = static_cast<std::int16_t>(kGridWidth / 2);
        m_ballY = static_cast<std::int16_t>(kGridHeight - 2);
        m_ballVx = 1;
        m_ballVy = -1;
    }
    void Start() noexcept
    {
        if (m_state == PlayState::Ready || m_state == PlayState::Paused)
        {
            m_state = PlayState::Running;
        }
    }
    void TogglePause() noexcept
    {
        if (m_state == PlayState::Running || m_state == PlayState::Paused)
        {
            m_state = (m_state == PlayState::Running) ? PlayState::Paused : PlayState::Running;
        }
    }
    void SetDirection(Direction direction) noexcept
    {
        const auto d = static_cast<std::uint8_t>(direction);
        if (d <= 3U &&
            !(m_snakeLength > 1U && ((d ^ static_cast<std::uint8_t>(m_direction)) == 2U)))
        {
            m_pendingDirection = direction;
        }
    }
    void MovePaddle(std::int16_t delta) noexcept
    {
        const std::int32_t nx = static_cast<std::int32_t>(m_paddleX) + delta;
        const std::int32_t mx = static_cast<std::int32_t>(kGridWidth - m_paddleWidth);
        m_paddleX = static_cast<std::int16_t>((nx < 0) ? 0 : ((nx > mx) ? mx : nx));
    }
    void SetTickIntervalMs(std::uint32_t intervalMs) noexcept
    {
        m_tickIntervalMs = (intervalMs == 0U) ? 1U : intervalMs;
    }
    void StepTick() noexcept;
    [[nodiscard]] std::uint32_t AdvanceMs(std::uint32_t deltaMs) noexcept
    {
        if (m_state != PlayState::Running)
        {
            return 0U;
        }
        m_accumulatorMs += deltaMs;
        std::uint32_t count = 0U;
        while (m_accumulatorMs >= m_tickIntervalMs && m_state == PlayState::Running)
        {
            m_accumulatorMs -= m_tickIntervalMs;
            StepTick();
            ++count;
        }
        return count;
    }

    [[nodiscard]] foundation::Status DrawToBuffer(std::span<std::uint16_t> rgb565Buffer,
                                                  std::uint16_t width,
                                                  std::uint16_t height) const noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

    [[nodiscard]] ArcadeMode Mode() const noexcept { return m_mode; }
    [[nodiscard]] PlayState State() const noexcept { return m_state; }
    [[nodiscard]] std::uint32_t Score() const noexcept { return m_score; }
    [[nodiscard]] std::uint32_t HighScore() const noexcept { return m_highScore; }
    [[nodiscard]] std::uint32_t Ticks() const noexcept { return m_ticks; }
    [[nodiscard]] bool WrapWalls() const noexcept { return m_wrapWalls; }
    [[nodiscard]] std::uint16_t SnakeLength() const noexcept { return m_snakeLength; }
    [[nodiscard]] GridPoint SnakeHead() const noexcept { return m_snakeBody[0U]; }
    [[nodiscard]] GridPoint SnakeSegment(std::size_t index) const noexcept
    {
        return (index < m_snakeLength) ? m_snakeBody[index] : GridPoint{-1, -1};
    }
    [[nodiscard]] GridPoint FoodPosition() const noexcept { return m_food; }
    [[nodiscard]] std::int16_t PaddleX() const noexcept { return m_paddleX; }
    [[nodiscard]] std::int16_t BallX() const noexcept { return m_ballX; }
    [[nodiscard]] std::int16_t BallY() const noexcept { return m_ballY; }
    [[nodiscard]] std::uint8_t Lives() const noexcept { return m_lives; }
    [[nodiscard]] std::uint16_t BricksRemaining() const noexcept
    {
        std::uint16_t n = 0U;
        for (const std::uint8_t b : m_bricks)
        {
            n = static_cast<std::uint16_t>(n + (b != 0U ? 1U : 0U));
        }
        return n;
    }

private:
    void StepSnake() noexcept;
    void StepBreakout() noexcept;
    void SpawnFood() noexcept;
    void UpdateHighScore() noexcept
    {
        m_highScore = (m_score > m_highScore) ? m_score : m_highScore;
    }
    void DrawSnake(std::span<std::uint16_t> buf, std::uint16_t width,
                   std::uint16_t height) const noexcept;
    void DrawBreakout(std::span<std::uint16_t> buf, std::uint16_t width,
                      std::uint16_t height) const noexcept;
    [[nodiscard]] bool OccupiesSnake(GridPoint point) const noexcept;
    [[nodiscard]] std::uint32_t NextRandom() noexcept
    {
        std::uint32_t x = m_rngState;
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        return (m_rngState = x);
    }

    ArcadeMode m_mode{ArcadeMode::Snake};
    PlayState m_state{PlayState::Ready};
    Direction m_direction{Direction::Right};
    Direction m_pendingDirection{Direction::Right};
    bool m_wrapWalls{false};
    std::uint8_t m_lives{kDefaultLives};
    std::uint16_t m_snakeLength{0U};
    std::uint32_t m_score{0U};
    std::uint32_t m_highScore{0U};
    std::uint32_t m_ticks{0U};
    std::uint32_t m_rngState{1U};
    std::uint32_t m_tickIntervalMs{kDefaultTickIntervalMs};
    std::uint32_t m_accumulatorMs{0U};
    GridPoint m_food{0, 0};
    std::int16_t m_paddleX{0};
    std::int16_t m_paddleWidth{4};
    std::int16_t m_ballX{0};
    std::int16_t m_ballY{0};
    std::int16_t m_ballVx{1};
    std::int16_t m_ballVy{-1};
    std::array<GridPoint, kMaxSnakeLength> m_snakeBody{};
    std::array<std::uint8_t, kBrickCount> m_bricks{};
};

} // namespace gbx::apps::native_games
