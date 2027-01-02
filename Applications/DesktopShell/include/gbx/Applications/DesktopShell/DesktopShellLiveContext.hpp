/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellLiveContext.hpp
 *
 * Frozen Layer 4 live-service binding contract connecting `DesktopShell` to
 * real runtime storage, clock, radios, audio, GNSS, CompanionBridge, and
 * `.gbx` package launching without introducing Layer 1/3 header dependencies.
 */

#pragma once
#include "gbx/Applications/DesktopShell/ShellPolicy.hpp"

#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/Networking/WifiProfile.hpp"
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/StaticString.hpp"

namespace gbx::apps
{
namespace ai_assistant
{
class AiLiveBinding;
}
namespace book_reader
{
class BookLibrarySession;
}
namespace emulators
{
class EmulatorLiveLibrary;
}
namespace file_manager
{
class FileBrowserLiveVfs;
}
namespace launcher
{
class LauncherLiveBinding;
}
namespace mail_client
{
class MailLiveBinding;
}
namespace media_player
{
class MediaLiveAudioBinding;
}
namespace mesh_communicator
{
class MeshLiveBinding;
}
namespace native_games
{
class ArcadeSavePersistence;
class IArcadeSavePort;
} // namespace native_games
namespace offline_maps
{
class MapLiveOverlay;
}
namespace pocket_pim
{
class IPimStoragePort;
class PimStorageSync;
} // namespace pocket_pim
namespace profiles
{
class ProfileLiveBinding;
}
namespace roguelike
{
class DungeonSavePersistence;
class IDungeonSavePort;
} // namespace roguelike
namespace rss_reader
{
class RssLiveBinding;
}
namespace security_vault
{
class TotpVaultPersistence;
struct VaultFileHooks;
} // namespace security_vault
namespace shell
{
class ShellLiveSession;
}
namespace telegram_communicator
{
class TelegramLiveBinding;
}
namespace terminal
{
class TerminalLiveSession;
}
} // namespace gbx::apps

namespace gbx::apps::desktop_shell
{

/// @brief Default public TLS 1.3 CompanionBridge endpoint hosted on the live server.
inline constexpr std::string_view kDefaultBridgeHost{"198.244.165.114:8443"};

/// @brief Public SPKI SHA-256 certificate pin of the live CompanionBridge TLS 1.3 server.
inline constexpr std::string_view kDefaultBridgeSpkiPin{
    "bumA5xc88ldT1YzRsq77G6ILU42HMmck4cZs6/KBfKo="};

/// @brief Live calendar date/time and UTC epoch pushed from `WallClockManager`.
struct LiveWallClockSnapshot
{
    std::uint16_t year{2026U};
    std::uint8_t month{12U};
    std::uint8_t day{27U};
    std::uint8_t weekday{0U}; // 0 = Sun, 1 = Mon, ..., 6 = Sat.
    std::uint8_t hour{12U};
    std::uint8_t minute{0U};
    std::uint8_t second{0U};
    std::int16_t tzOffsetMinutes{180};
    std::uint64_t utcEpochSeconds{1798372800ULL};
    bool synced{false};
};

/// @brief Live GNSS fix pushed from `NavigationBroker` / UART1 u-blox receiver.
struct LiveGnssSnapshot
{
    std::int32_t latMicroDeg{0};
    std::int32_t lonMicroDeg{0};
    std::int32_t altMm{0};
    std::uint16_t speedCmPerSec{0U};
    std::uint8_t satellites{0U};
    bool hasFix{false};
};

/// @brief Live Wi-Fi and CompanionBridge transport status for UI status bar & views.
struct LiveBridgeStatus
{
    bool wifiConnected{false};
    bool bridgeConnected{false};
    std::int8_t wifiRssiDbm{0};
    std::uint16_t pendingOutbox{0U};
    std::uint32_t commsVersion{0U};
    foundation::StaticString<47U> endpoint{kDefaultBridgeHost};
};

/// @brief Persistable settings snapshot flushed to `/flash` on user or OOBE changes.
struct LiveSettingsSnapshot
{
    foundation::StaticString<15U> theme{"obsidian"};
    foundation::StaticString<7U> language{"en"};
    foundation::StaticString<15U> unlockPin{};
    foundation::StaticString<15U> panicPin{};
    foundation::StaticString<47U> bridgeHost{kDefaultBridgeHost};
    foundation::StaticString<79U> bridgeToken{};
    foundation::StaticString<32U> wifiSsid{};
    foundation::StaticString<64U> wifiPassword{};
    std::uint8_t loraRegion{0U};
    std::int16_t tzOffsetMinutes{180};
    bool oobeCompleted{false};
    bool finishingSetup{}; // Force the ordered commit even when intentionally repeating setup.
    SecurityPolicy policy{};
    DevicePins pins{};
};

[[nodiscard]] inline bool ValidSetupPins(std::string_view unlock, std::string_view panic) noexcept
{
    const auto valid = [](std::string_view value) noexcept
    {
        return value.size() >= 4U && value.size() <= 8U &&
               value.find_first_not_of("0123456789") == std::string_view::npos;
    };
    return valid(unlock) && valid(panic) && unlock != panic;
}
/// @brief Single real nearby Wi-Fi AP returned by the ESP32-S3 radio scanner.
struct LiveWifiScanEntry
{
    foundation::StaticString<32U> ssid{};
    std::int8_t rssiDbm{-100};
    std::uint8_t channel{0U};
    std::uint8_t authMode{0U};
};

using PersistSettingsFn = void (*)(void* ctx, const LiveSettingsSnapshot& snapshot) noexcept;
using LaunchGbxPackageFn = bool (*)(void* ctx, std::string_view appId) noexcept;
using SetUsbModeFn = bool (*)(void* ctx, std::uint8_t usbMode) noexcept;
using ConfigureBridgeFn = bool (*)(void* ctx, std::string_view hostPort,
                                   std::string_view token) noexcept;
using ScanWifiNetworksFn = bool (*)(void* ctx, LiveWifiScanEntry* outEntries,
                                    std::size_t maxEntries, std::size_t& outCount) noexcept;
using ConnectWifiFn = bool (*)(void* ctx, std::string_view ssid,
                               std::string_view password) noexcept;
using TelegramQrActionFn = bool (*)(void* ctx, std::uint8_t action, std::string_view arg) noexcept;

/// @brief Live Telegram QR authentication state relayed by CompanionBridge.
enum class TelegramAuthState : std::uint8_t
{
    Unknown = 0U,
    Unauthenticated = 1U,
    QrPending = 2U,
    TwoFaRequired = 3U,
    Authorized = 4U,
    Error = 5U,
};

/// @brief Snapshot of Telegram QR/2FA login state rendered by `DesktopShell`.
struct LiveTelegramAuthStatus
{
    TelegramAuthState state{TelegramAuthState::Unknown};
    std::uint32_t authVersion{0U};
    std::uint64_t expiresAtSec{0ULL};
    foundation::StaticString<95U> qrUrl{};
    foundation::StaticString<31U> accountLabel{};
    foundation::StaticString<39U> errorText{};
};

/// @brief Live hardware memory, storage mount, boot metadata, and notification counters.
struct LiveSystemStats
{
    std::uint32_t psramFreeKb{0U};
    std::uint32_t psramTotalKb{0U};
    std::uint32_t sramUsedKb{0U};
    std::uint32_t sramTotalKb{0U};
    std::uint32_t flashFreeKb{0U};
    std::uint32_t flashTotalKb{0U};
    std::uint32_t sdFreeKb{0U};
    std::uint32_t sdTotalKb{0U};
    std::uint32_t rollbackIndex{0U};
    std::uint16_t unreadNotifications{0U};
    std::uint8_t activeSlot{0U}; // 0 = Slot A, 1 = Slot B.
    bool bootVerified{false};
    bool bootLocked{false};
    bool flashMounted{false};
    bool sdMounted{false};
};

struct LiveRadioSettings
{
    std::uint8_t region{0U};
    api::mesh_radio::ModemPresetKind preset{api::mesh_radio::ModemPresetKind::MeshCoreStandard};
    std::int8_t powerDbm{14};
};

/// A zero total denotes unavailable data. Sizes are in bytes, including for large SD cards.
struct LiveUsage
{
    std::uint64_t usedBytes{}, totalBytes{};
    bool operator==(const LiveUsage&) const noexcept = default;
};

struct LiveBootStatus
{
    char slot{}; // Zero when neither copy supplies a valid A/B slot.
    std::uint16_t rollbacks{};
    bool confirmed{}, pending{};
    std::string_view lockState{};
    bool operator==(const LiveBootStatus&) const noexcept = default;
};

struct LiveTelemetry
{
    LiveBootStatus boot{};
    LiveUsage psram{}, dram{}, flash{}, sd{};
    std::uint32_t stackFreeBytes{UINT32_MAX}; // Outside the Core 0 stack, or unavailable.
    std::uint16_t abiMajor{}, abiMinor{};
    bool operator==(const LiveTelemetry&) const noexcept = default;
};

/// @brief Non-owning live binding table injected into `DesktopShell` by the system image.
///
/// Every pointer defaults to `nullptr` so standalone host rendering and unit tests
/// remain completely deterministic without requiring live peripherals.
struct DesktopShellLiveContext
{
    bool commsDirty{};
    foundation::StaticString<47> commsStatus{};
    ai_assistant::AiLiveBinding* ai{nullptr};
    book_reader::BookLibrarySession* books{nullptr};
    emulators::EmulatorLiveLibrary* emulators{nullptr};
    file_manager::FileBrowserLiveVfs* files{nullptr};
    launcher::LauncherLiveBinding* launcher{nullptr};
    mail_client::MailLiveBinding* mail{nullptr};
    media_player::MediaLiveAudioBinding* media{nullptr};
    mesh_communicator::MeshLiveBinding* mesh{nullptr};
    native_games::ArcadeSavePersistence* arcadeSaves{nullptr};
    native_games::IArcadeSavePort* arcadePort{nullptr};
    offline_maps::MapLiveOverlay* maps{nullptr};
    pocket_pim::PimStorageSync* pim{nullptr};
    pocket_pim::IPimStoragePort* pimPort{nullptr};
    profiles::ProfileLiveBinding* profiles{nullptr};
    roguelike::DungeonSavePersistence* dungeonSaves{nullptr};
    roguelike::IDungeonSavePort* dungeonPort{nullptr};
    rss_reader::RssLiveBinding* rss{nullptr};
    security_vault::TotpVaultPersistence* vault{nullptr};
    const security_vault::VaultFileHooks* vaultHooks{nullptr};
    shell::ShellLiveSession* shell{nullptr};
    telegram_communicator::TelegramLiveBinding* telegram{nullptr};
    terminal::TerminalLiveSession* terminal{nullptr};

    void* hostCtx{nullptr};
    PersistSettingsFn persistSettings{nullptr};
    LaunchGbxPackageFn launchGbxPackage{nullptr};
    SetUsbModeFn setUsbMode{nullptr};
    ConfigureBridgeFn configureBridge{nullptr};
    ScanWifiNetworksFn scanWifiNetworks{nullptr};
    ConnectWifiFn connectWifi{nullptr};
    TelegramQrActionFn telegramAuthAction{nullptr};

    LiveBridgeStatus bridgeStatus{};
    std::span<const api::networking::WifiScanEntry> wifiScan{};
    bool wifiScanRequested{};
    bool wifiScanning{};
    bool wifiScanFailed{};
    bool wifiScanCancel{};
    bool (*applyTimeZone)(void*, std::int16_t) noexcept {nullptr};
    bool settingsSaved{true};
    LiveRadioSettings radio{};
    bool (*configureRadio)(void*, LiveRadioSettings) noexcept {nullptr};
    std::uint32_t airtimeMs{0U};
    std::uint32_t budgetMs{0U};
    foundation::StaticString<64U> meshStatus{};
    bool meshChanged{false};
    LiveTelemetry telemetry{};
    bool meshReceiving{};
    std::int16_t meshRssiDbm{};
    std::uint64_t meshHeardMs{};
    // Some Wi-Fi adapters only report association, with a nominal RSSI.
    bool wifiRssiMeasured{true};
    LiveSystemStats sysStats{};
    LiveTelegramAuthStatus telegramAuth{};
};

} // namespace gbx::apps::desktop_shell
