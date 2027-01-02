/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File:   DesktopShell.hpp — Portable zero-heap 320x240 RGB565 desktop shell.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string_view>

#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Rgb565Canvas.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Input/TouchGestureRecognizer.hpp"
#include "gbx/Api/UserInterface/StatusBarRenderer.hpp"
#include "gbx/Api/UserInterface/ThemePalette.hpp"
#include "gbx/Api/UserInterface/UiFastRender.hpp"
#include "gbx/Api/UserInterface/UiGestureRouter.hpp"
#include "gbx/Api/UserInterface/UiLayoutEngine.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Api/UserInterface/UiTree.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellIndicators.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellTouchState.hpp"
#include "gbx/Applications/DesktopShell/E72Animator.hpp"
#include "gbx/Applications/DesktopShell/E72State.hpp"
#include "gbx/Applications/DesktopShell/ShellSecurityState.hpp"
#include "gbx/Applications/DesktopShell/ShellTypes.hpp"
#include "gbx/Applications/Launcher/LauncherModel.hpp"
#include "gbx/Applications/Profiles/ProfileSwitcherModel.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::apps::desktop_shell
{

class DesktopShell
{
public:
    friend struct TouchDispatch;
    using UiThemeMode = api::user_interface::UiThemeMode;
    using ThemePalette = api::user_interface::ThemePalette;
    using StatusBarState = api::user_interface::StatusBarState;
    using UiBuilder = api::user_interface::tree::UiBuilder;
    using NodeId = api::user_interface::tree::NodeId;
    using E72ThemeId = api::graphics::e72::E72ThemeId;
    using Locale = launcher::Locale;
    using ProfileId = profiles::ProfileId;
    using ProfileModel = profiles::ProfileSwitcherModel;

    static constexpr std::uint16_t kDisplayWidth = 320U;
    static constexpr std::uint16_t kDisplayHeight = 240U;
    static constexpr std::size_t kFramebufferPixels =
        static_cast<std::size_t>(kDisplayWidth) * static_cast<std::size_t>(kDisplayHeight);
    static constexpr std::size_t kActiveAppStorageBytes = 82432U;
    static constexpr std::size_t kActiveAppStorageAlign = 8U;
    static constexpr std::size_t kMaxSearchQueryBytes = 32U;
    static constexpr std::uint64_t kPowerLongPressMs = 700ULL;

    DesktopShell() noexcept;
    ~DesktopShell() noexcept;
    DesktopShell(const DesktopShell&) = delete;
    DesktopShell& operator=(const DesktopShell&) = delete;
    DesktopShell(DesktopShell&&) = delete;
    DesktopShell& operator=(DesktopShell&&) = delete;

    void SetSystemActionCallback(SystemActionFn callback, void* ctx) noexcept
    {
        m_systemActionFn = callback;
        m_systemActionCtx = ctx;
    }
    void RequestSystemAction(SystemAction action) noexcept
    {
        if (m_systemActionFn != nullptr)
        {
            m_systemActionFn(m_systemActionCtx, action);
        }
    }
    void BindLiveContext(DesktopShellLiveContext* ctx) noexcept;
    [[nodiscard]] DesktopShellLiveContext* LiveContext() noexcept { return m_liveCtx; }
    [[nodiscard]] const DesktopShellLiveContext* LiveContext() const noexcept { return m_liveCtx; }
    void SetLiveWallClock(const LiveWallClockSnapshot& clock) noexcept;
    [[nodiscard]] const LiveWallClockSnapshot& LiveClock() const noexcept { return m_liveClock; }
    void SetLiveGnss(const LiveGnssSnapshot& gnss) noexcept { m_liveGnss = gnss; }
    [[nodiscard]] const LiveGnssSnapshot& LiveGnss() const noexcept { return m_liveGnss; }
    void ApplyPersistedSettings(const LiveSettingsSnapshot& snapshot) noexcept;
    [[nodiscard]] LiveSettingsSnapshot BuildSettingsSnapshot() const noexcept;
    void NotifySettingsChanged() noexcept;
    void RestoreSecurity(const LiveSettingsSnapshot& snapshot) noexcept;
    bool SetSecurityPolicy(SecurityPolicy policy) noexcept;
    void TickSecurity(std::uint64_t nowMs, bool activity) noexcept;
    void ScrubClipboard() noexcept;
    bool CopySensitive(std::string_view text, std::uint64_t nowMs) noexcept;
    VaultAttempts& Attempts() noexcept { return m_security.vaultAttempts; }
    void SaveRadioRegion(std::uint8_t region) noexcept;
    void SetInputLayout(bool russian) noexcept;
    [[nodiscard]] bool IsTouchScrolling() const noexcept { return m_touch.scrolling; }
    void HandleInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
    void HandleTouchGesture(const api::input::TouchGestureEvent& gesture,
                            std::uint64_t nowMs) noexcept;
    [[nodiscard]] api::user_interface::tree::UiGestureEvent
    HandleTouch(const api::input::TouchEvent& touch) noexcept;
    void Tick(std::uint64_t nowMs) noexcept;
    void Render(std::span<std::uint16_t> framebuffer320x240) noexcept;
    void OpenApp(ActiveAppId appId, std::uint64_t nowMs = 0ULL) noexcept;
    void OpenCatalogApp(std::string_view appId, std::uint64_t nowMs) noexcept;
    void ReturnHome() noexcept;

    void LockScreen(std::uint64_t nowMs) noexcept;
    void OpenPowerMenu(std::uint64_t nowMs) noexcept;
    void StartWifiPicker(std::uint64_t nowMs) noexcept;
    void StartOobe(std::uint64_t nowMs = 0ULL) noexcept;
    void ConfigurePins(std::string_view unlockPin, std::string_view panicPin) noexcept;
    void SetPocketGuardEnabled(bool enabled) noexcept
    {
        m_security.m_lock.m_pocketGuardEnabled = enabled;
    }
    [[nodiscard]] PinAttemptOutcome SubmitLockPin(std::string_view pin,
                                                  std::uint64_t nowMs) noexcept;
    [[nodiscard]] bool IsLocked() const noexcept { return m_viewMode == ShellViewMode::LockScreen; }
    [[nodiscard]] bool IsOobeActive() const noexcept
    {
        return m_viewMode == ShellViewMode::OobeWizard;
    }
    [[nodiscard]] const ShellSecurityBundle& Security() const noexcept { return m_security; }
    [[nodiscard]] OobeConfig& MutableSetup() noexcept { return m_security.m_oobe; }
    [[nodiscard]] static const api::user_interface::tree::UiTree& LastUiTree() noexcept;
    static void AttachExternalUiTree(api::user_interface::tree::UiTree* externalTree) noexcept;

    void MarkDirty() noexcept { m_dirty = true; }
    void MarkDirtyRect(const api::graphics::Rectangle& rect) noexcept
    {
        m_dirtyTracker.MarkDirty(rect);
    }
    [[nodiscard]] api::graphics::Rectangle LastRenderedDirtyRect() const noexcept
    {
        return m_rendered.BoundingRect();
    }
    [[nodiscard]] auto LastRenderedRegions() const noexcept { return m_rendered.Rects(); }
    [[nodiscard]] bool NeedsContinuousTick() const noexcept;
    [[nodiscard]] bool NeedsRender(std::uint64_t nowMs) const noexcept;
    [[nodiscard]] bool NeedsGpsFix() const noexcept;
    void SetPowerTelemetry(const ShellPowerTelemetry& telemetry) noexcept;
    [[nodiscard]] const ShellPowerTelemetry& PowerTelemetry() const noexcept;
    [[nodiscard]] bool BatteryKnown() const noexcept { return m_battery.valid; }
    [[nodiscard]] bool BatteryCritical() const noexcept { return m_battery.critical; }
    [[nodiscard]] bool CheckpointBattery() noexcept;
    [[nodiscard]] std::uint8_t BatteryPercent() const noexcept { return m_battery.percent; }
    [[nodiscard]] bool IsCharging() const noexcept { return m_battery.charging; }
    void SetThemeMode(UiThemeMode mode) noexcept
    {
        m_theme = ThemePalette::ForMode(mode);
        m_e72Theme = (mode == UiThemeMode::DaylightHighContrast) ? E72ThemeId::SilverWhite
                                                                 : E72ThemeId::ZodiumGraphite;
        MarkDirty();
    }
    void ToggleTheme() noexcept
    {
        SetThemeMode(m_theme.m_mode == UiThemeMode::ObsidianNight
                         ? UiThemeMode::DaylightHighContrast
                         : UiThemeMode::ObsidianNight);
    }
    void SetLocale(Locale locale) noexcept
    {
        m_launcher.SetLocale(locale);
        MarkDirty();
        SyncStatusBar(m_lastNowMs);
    }
    void ToggleLocale() noexcept { SetLocale(IsRussian() ? Locale::English : Locale::Russian); }
    void SetBatteryState(std::uint8_t percent, bool charging, bool valid = true,
                         bool lowWarning = false, bool critical = false) noexcept;
    void SetE72Theme(E72ThemeId id) noexcept
    {
        m_e72Theme = id;
        m_theme =
            ThemePalette::ForMode(id == E72ThemeId::SilverWhite ? UiThemeMode::DaylightHighContrast
                                                                : UiThemeMode::ObsidianNight);
        MarkDirty();
    }
    void CycleE72Theme() noexcept
    {
        SetE72Theme(static_cast<E72ThemeId>((static_cast<std::uint8_t>(m_e72Theme) + 1U) % 3U));
    }
    [[nodiscard]] E72ThemeId E72Theme() const noexcept { return m_e72Theme; }
    [[nodiscard]] e72_ui::E72HomeMode HomeMode() const noexcept { return m_homeMode; }
    void SetHomeMode(e72_ui::E72HomeMode mode, std::uint64_t nowMs = 0ULL) noexcept;
    [[nodiscard]] e72_ui::E72MenuStyle MenuStyle() const noexcept { return m_menuStyle; }
    void ToggleMenuStyle() noexcept
    {
        m_menuStyle = (m_menuStyle == e72_ui::E72MenuStyle::Grid) ? e72_ui::E72MenuStyle::List
                                                                  : e72_ui::E72MenuStyle::Grid;
        MarkDirty();
    }
    [[nodiscard]] e72_ui::E72FolderId ActiveFolder() const noexcept { return m_activeFolder; }
    void OpenMainMenu(std::uint64_t nowMs = 0ULL) noexcept;
    [[nodiscard]] bool ThemeEffectsEnabled() const noexcept { return m_animator.Enabled(); }
    void SetThemeEffectsEnabled(bool enabled) noexcept { m_animator.SetEnabled(enabled); }
    [[nodiscard]] bool IsAnimating() const noexcept { return m_animator.IsAnimating(); }
    [[nodiscard]] ShellViewMode ViewMode() const noexcept { return m_viewMode; }
    [[nodiscard]] MenuModalKind ActiveModal() const noexcept { return m_modalKind; }
    [[nodiscard]] std::size_t HomeSelection() const noexcept { return m_homeCursor; }
    [[nodiscard]] ActiveAppId CurrentApp() const noexcept { return m_activeApp; }
    [[nodiscard]] UiThemeMode ThemeMode() const noexcept { return m_theme.m_mode; }
    [[nodiscard]] Locale CurrentLocale() const noexcept { return m_launcher.CurrentLocale(); }
    [[nodiscard]] ProfileId ActiveProfile() const noexcept { return m_profiles.ActiveProfile(); }
    [[nodiscard]] const launcher::LauncherModel& Launcher() const noexcept { return m_launcher; }
    [[nodiscard]] launcher::LauncherModel& MutableLauncher() noexcept { return m_launcher; }
    [[nodiscard]] const ProfileModel& Profiles() const noexcept { return m_profiles; }
    [[nodiscard]] ProfileModel& MutableProfiles() noexcept { return m_profiles; }
    [[nodiscard]] const ThemePalette& Theme() const noexcept { return m_theme; }
    [[nodiscard]] const StatusBarState& StatusBar() const noexcept { return m_statusBar; }
    [[nodiscard]] std::uint64_t LastNowMs() const noexcept { return m_lastNowMs; }
    [[nodiscard]] std::uint32_t FrameCounter() const noexcept { return m_frameCounter; }
    [[nodiscard]] std::size_t ActiveCursor() const noexcept { return m_activeCursor; }
    void SetActiveCursor(std::size_t cursor) noexcept { m_activeCursor = cursor; }
    [[nodiscard]] std::uint8_t ActiveSubTab() const noexcept { return m_activeSubTab; }
    void SetActiveSubTab(std::uint8_t tab) noexcept { m_activeSubTab = tab; }
    [[nodiscard]] std::uint8_t ActiveEmulatorCore() const noexcept { return m_activeEmulatorCore; }
    void SetActiveEmulatorCore(std::uint8_t core) noexcept { m_activeEmulatorCore = core; }
    [[nodiscard]] bool ActiveDetailOpen() const noexcept { return m_activeDetailOpen; }
    void SetActiveDetailOpen(bool open) noexcept { m_activeDetailOpen = open; }
    [[nodiscard]] std::uint64_t LastTickMs() const noexcept { return m_lastTickMs; }
    void SetLastTickMs(std::uint64_t ms) noexcept { m_lastTickMs = ms; }

    template <typename StateT> [[nodiscard]] StateT* ActiveStateAs() noexcept
    {
        return m_activeStorageUsed ? reinterpret_cast<StateT*>(m_activeStorage.data()) : nullptr;
    }
    template <typename StateT> [[nodiscard]] const StateT* ActiveStateAs() const noexcept
    {
        return m_activeStorageUsed ? reinterpret_cast<const StateT*>(m_activeStorage.data())
                                   : nullptr;
    }
    template <typename StateT> StateT* EmplaceActiveState() noexcept
    {
        static_assert(sizeof(StateT) <= kActiveAppStorageBytes, "App state exceeds union storage");
        static_assert(alignof(StateT) <= kActiveAppStorageAlign, "App state alignment too large");
        DestroyActiveState();
        auto* ptr = new (m_activeStorage.data()) StateT();
        m_activeStorageUsed = [](void* raw) noexcept { static_cast<StateT*>(raw)->~StateT(); };
        return ptr;
    }
    void DestroyActiveState() noexcept
    {
        if (m_activeStorageUsed != nullptr)
        {
            m_activeStorageUsed(m_activeStorage.data());
            m_activeStorageUsed = nullptr;
        }
    }

    [[nodiscard]] bool IsRussian() const noexcept { return CurrentLocale() == Locale::Russian; }
    [[nodiscard]] std::string_view Tr(std::string_view en, std::string_view ru) const noexcept
    {
        return IsRussian() ? ru : en;
    }
    [[nodiscard]] std::string_view ActiveTitle() const noexcept;
    void SyncStatusBar(std::uint64_t nowMs) noexcept;
    void BuildHomeNodes(UiBuilder& b, NodeId body) const noexcept;
    void BuildMainMenuNodes(UiBuilder& b, NodeId body) const noexcept;
    void BuildTaskSwitcherNodes(UiBuilder& b, NodeId screen) const noexcept;
    void BuildModalNodes(UiBuilder& b, NodeId screen) const noexcept;
    void BuildSearchNodes(UiBuilder& b, NodeId body) const noexcept;
    void BuildLockScreenNodes(UiBuilder& b, NodeId body) const noexcept;
    void BuildPowerMenuNodes(UiBuilder& b, NodeId screen) const noexcept;
    void BuildOobeNodes(UiBuilder& b, NodeId body) const noexcept;

private:
    void ActivateStandby(e72_ui::E72HomeMode mode, std::uint64_t nowMs) noexcept;
    void HandleHomeInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
    void HandleMenuInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
    void HandleModalInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
    void HandleTaskInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
    void HandleSearchInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
    void HandleLockScreenInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
    void HandleLockScreenTap(const api::user_interface::tree::UiHitResult& hit,
                             std::uint64_t nowMs) noexcept;
    void HandlePowerMenuInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
    void HandleOobeInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
    bool HandleTreeTouchOverlay(const api::input::TouchGestureEvent& gesture,
                                std::uint64_t nowMs) noexcept;
    void StepTouchGestures(std::uint64_t nowMs) noexcept;
    void ApplyTouchGesture(const api::user_interface::tree::UiGestureEvent& gest,
                           std::uint64_t nowMs) noexcept;
    void RefreshCalendar() noexcept;
    void ActivateMenuSlot(std::size_t index, std::uint64_t nowMs) noexcept;
    void BuildStandbyNodes(UiBuilder& b, NodeId body, e72_ui::E72HomeMode mode,
                           std::int32_t offsetX) const noexcept;

    launcher::LauncherModel m_launcher{};
    ProfileModel m_profiles{};
    ThemePalette m_theme{};
    StatusBarState m_statusBar{};
    ShellTouchState m_touch{};
    char m_inputLanguage{};
    ShellSecurityBundle m_security{};
    foundation::StaticString<kMaxSearchQueryBytes> m_searchQuery{};
    std::size_t m_searchCursor{0U};
    std::size_t m_homeCursor{4U};
    std::size_t m_standbyFocus{0U};
    std::size_t m_taskCursor{0U};
    std::size_t m_modalCursor{0U};
    e72_ui::E72Animator m_animator{};
    E72ThemeId m_e72Theme{E72ThemeId::ZodiumGraphite};
    e72_ui::E72HomeMode m_homeMode{e72_ui::E72HomeMode::Business};
    e72_ui::E72MenuStyle m_menuStyle{e72_ui::E72MenuStyle::Grid};
    e72_ui::E72FolderId m_activeFolder{e72_ui::E72FolderId::Root};
    MenuModalKind m_modalKind{MenuModalKind::None};
    std::array<ActiveAppId, 4U> m_recentApps{};
    std::size_t m_activeCursor{0U};
    std::uint8_t m_activeSubTab{0U};
    std::uint8_t m_activeEmulatorCore{0U};
    bool m_activeDetailOpen{false};
    ShellBatteryState m_battery{};
    bool m_dirty{true};
    bool m_hasFullFrameRendered{false};
    api::user_interface::tree::UiDirtyTracker m_dirtyTracker{};
    api::user_interface::tree::UiDirtyTracker m_rendered{};
    bool m_focusDamage{};
    void BuildScene() noexcept;
    bool UpdateRetained(api::user_interface::tree::UiTree& tree) noexcept;
    ShellViewMode m_viewMode{ShellViewMode::HomeGrid};
    ActiveAppId m_activeApp{ActiveAppId::None};
    ShellPowerTelemetry m_powerTelemetry{};
    std::uint64_t m_lastNowMs{0ULL};
    std::uint64_t m_lastTickMs{0ULL};
    std::uint64_t m_lastRenderedMinute{UINT64_MAX};
    std::uint64_t m_lastRealtimeRenderMs{0ULL};
    std::uint32_t m_frameCounter{0U};
    SystemActionFn m_systemActionFn{nullptr};
    void* m_systemActionCtx{nullptr};
    DesktopShellLiveContext* m_liveCtx{nullptr};
    LiveIndicators m_indicators{};
    LiveAgenda m_agenda{};
    LiveWallClockSnapshot m_liveClock{};
    LiveGnssSnapshot m_liveGnss{};
    ActiveDestroyFn m_activeStorageUsed{nullptr};
    alignas(
        kActiveAppStorageAlign) std::array<std::uint8_t, kActiveAppStorageBytes> m_activeStorage{};
};

static_assert(sizeof(DesktopShell) <= 86016U, "DesktopShell must fit in <= 84 KiB static memory");

} // namespace gbx::apps::desktop_shell
