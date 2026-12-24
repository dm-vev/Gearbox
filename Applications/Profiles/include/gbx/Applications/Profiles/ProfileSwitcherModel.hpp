#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::profiles
{

enum class ProfileId : std::uint8_t
{
    Normal = 0U,
    Silent = 1U,
    Outdoor = 2U,
    Eco = 3U,
    Airplane = 4U,
};

struct ProfilePolicy
{
    ProfileId id{ProfileId::Normal};
    std::string_view nameEn{};
    std::string_view nameRu{};
    std::uint8_t backlightPercent{65U};
    bool loraRxEnabled{true};
    bool loraTxEnabled{true};
    bool wifiAutoSyncEnabled{true};
    bool wifiBurstAllowed{true};
    bool vibrationEnabled{true};
    bool audioAlertsEnabled{true};
    std::uint16_t syncIntervalMinutes{15U};
};

class ProfileSwitcherModel
{
public:
    static constexpr std::size_t kProfileCount = 5U;
    static constexpr std::size_t kMaxPayloadBytes = 64U;
    static constexpr std::uint32_t kCheckpointMagic = 0x50524F46U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    static constexpr std::uint32_t kFlagLoraRx = 1U << 0U;
    static constexpr std::uint32_t kFlagLoraTx = 1U << 1U;
    static constexpr std::uint32_t kFlagWifiAutoSync = 1U << 2U;
    static constexpr std::uint32_t kFlagWifiBurst = 1U << 3U;
    static constexpr std::uint32_t kFlagVibration = 1U << 4U;
    static constexpr std::uint32_t kFlagAudioAlerts = 1U << 5U;
    static constexpr std::uint32_t kFlagHighBacklight = 1U << 6U;
    static constexpr std::uint32_t kFlagEcoBacklight = 1U << 7U;

    ProfileSwitcherModel() noexcept = default;

    [[nodiscard]] static const ProfilePolicy& PolicyFor(ProfileId id) noexcept;
    [[nodiscard]] static gbx::foundation::Expected<ProfileId>
    ParseProfileName(std::string_view name) noexcept;

    [[nodiscard]] ProfileId ActiveProfile() const noexcept;
    [[nodiscard]] const ProfilePolicy& ActivePolicy() const noexcept;
    void SetProfile(ProfileId id) noexcept;

    [[nodiscard]] gbx::foundation::Status ActivateTimedSilent(std::uint64_t nowMs,
                                                              std::uint64_t durationMs) noexcept;
    void CancelTimedOverride() noexcept;
    [[nodiscard]] bool Tick(std::uint64_t nowMs) noexcept;

    [[nodiscard]] bool IsTimedOverrideActive() const noexcept;
    [[nodiscard]] ProfileId FallbackProfile() const noexcept;
    [[nodiscard]] std::uint64_t OverrideExpiresAtMs() const noexcept;
    [[nodiscard]] std::uint64_t RemainingOverrideMs(std::uint64_t nowMs) const noexcept;
    [[nodiscard]] std::uint32_t PolicyFlags() const noexcept;

    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    [[nodiscard]] gbx::foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

private:
    ProfileId m_activeProfile{ProfileId::Normal};
    ProfileId m_fallbackProfile{ProfileId::Normal};
    bool m_timedOverrideActive{false};
    std::uint64_t m_overrideExpiresAtMs{0U};
};

} // namespace gbx::apps::profiles
