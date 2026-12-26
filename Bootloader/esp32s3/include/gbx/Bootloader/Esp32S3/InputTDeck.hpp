#pragma once

#include <array>

#include "gbx/Bootloader/BootPlatform.hpp"
#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

struct I2c0TimingConfig
{
    u32 busKhz{400U};
    u16 sclLowPeriod{50U};
    u16 sclHighPeriod{44U};
    u16 sclWaitHighPeriod{6U};
    u16 sdaHold{12U};
    u16 sdaSample{12U};
    u16 sclStartHold{25U};
    u16 sclRstartSetup{25U};
    u16 sclStopHold{25U};
    u16 sclStopSetup{25U};
    u8 filterThreshold{2U};
};

class InputTDeck final : public IBootInput
{
public:
    static constexpr u32 kDefaultI2cKhz = 400U;
    static constexpr u32 kFallbackI2cKhz = 200U;
    static constexpr usize kTrackballQueueCapacity = 16U;

    InputTDeck() noexcept = default;

    void Init(bool enableI2cKeyboard = true) noexcept;

    [[nodiscard]] BootInputEvent Poll() noexcept override;
    [[nodiscard]] BootInputEvent PollTrackball() noexcept;
    [[nodiscard]] bool PollRawAscii(u8& outChar) noexcept;
    [[nodiscard]] BootTrackballState ReadBootTrackball() noexcept override;
    [[nodiscard]] bool I2cWriteBytes(u8 addr7, const u8* data, usize len,
                                     bool* outNack = nullptr) noexcept;
    [[nodiscard]] bool I2cWriteRead(u8 addr7, const u8* tx, usize txLen, u8* rx, usize rxLen,
                                    bool* outNack = nullptr) noexcept;
    void CaptureTrackballEdges(u32 nowMs) noexcept;
    bool InjectTrackballEdge(BootInputKey key, bool pressed, u32 nowMs) noexcept;
    [[nodiscard]] static I2c0TimingConfig ComputeI2c0Timing(u32 busKhz) noexcept;
    void NoteKeyboardNack() noexcept;

    void SetI2cPollIntervalMs(u32 intervalMs) noexcept
    {
        m_i2cPollIntervalMs = (intervalMs < 8u) ? 8u : ((intervalMs > 500u) ? 500u : intervalMs);
    }
    void SetKeyboardBacklight(u8 level) noexcept;
    void SetI2cSuspended(bool suspended) noexcept;

    [[nodiscard]] bool HasAnyTrackballActivity() const noexcept;
    [[nodiscard]] u32 I2cPollIntervalMs() const noexcept { return m_i2cPollIntervalMs; }
    [[nodiscard]] u32 I2cClockKhz() const noexcept { return m_i2cClockKhz; }
    [[nodiscard]] u32 DroppedTrackballPulses() const noexcept { return m_droppedPulses; }
    [[nodiscard]] bool IsI2cSuspended() const noexcept { return m_i2cSuspended; }
    [[nodiscard]] u8 KeyboardBacklightLevel() const noexcept { return m_keyboardBacklightLevel; }

private:
    void InitI2c0() noexcept;
    void ConfigureTrackballEdgeLatches() noexcept;
    bool PushTrackballEvent(const BootInputEvent& ev) noexcept;
    bool PopTrackballEvent(BootInputEvent& outEv) noexcept;
    void ConfigureOpenDrainPin(u8 gpio, u32 signalIdx) noexcept;
    void ResetI2cFifos() noexcept;
    [[nodiscard]] bool PrepareI2cTransfer() noexcept;
    [[nodiscard]] bool RunI2cTransaction(bool* outNack = nullptr) noexcept;
    [[nodiscard]] bool ReadKeyboardByte(u8& outChar) noexcept;
    [[nodiscard]] static BootInputKey MapAsciiToKey(u8 ch) noexcept;

    bool m_i2cEnabled{false};
    bool m_i2cSuspended{false};
    u8 m_keyboardBacklightLevel{0};
    u32 m_i2cClockKhz{kDefaultI2cKhz};
    u32 m_i2cPollIntervalMs{8};
    u32 m_lastI2cPollMs{0};
    u32 m_droppedPulses{0};
    std::array<bool, 4> m_prevHallLevels{};
    std::array<u32, 4> m_lastAxisPulseMs{};
    u32 m_lastVerticalPulseMs{0};
    bool m_clickPressed{false};
    u32 m_lastClickChangeMs{0};
    BootInputKey m_pendingReleaseKey{BootInputKey::None};
    std::array<BootInputEvent, kTrackballQueueCapacity> m_tbQueue{};
    u8 m_tbHead{0};
    u8 m_tbTail{0};
    u8 m_tbCount{0};
};

} // namespace gbx::bootloader::esp32s3
