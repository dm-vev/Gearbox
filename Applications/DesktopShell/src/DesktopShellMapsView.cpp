/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellMapsView.cpp
 * Offline Maps lifecycle, pan/zoom/waypoint actions, and Back popup dismissal.
 */
#include "DesktopShellMapsState.hpp"

#include <algorithm>
#include <array>

#include "gbx/Api/Navigation/GnssFix.hpp"
#include "gbx/Applications/OfflineMaps/MapLiveOverlay.hpp"

namespace gbx::apps::desktop_shell::views::maps_detail
{
void PatchLiveMapOverlay(const DesktopShell& shell) noexcept;
} // namespace gbx::apps::desktop_shell::views::maps_detail

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace maps_detail;

struct SavedWaypoints
{
    std::array<CustomPin, 4U> pins{};
    std::size_t count{0U};
    std::uint32_t nextTag{1U};
} g_savedWps{};

void AddWaypointAtCenter(MapsViewState& st) noexcept
{
    std::array<char, 24U> nameBuf{};
    foundation::BufferWriter nw{nameBuf};
    nw.write("WP-0").write_u64(st.nextWpTag++);
    const std::int32_t latE7 = st.viewer.GetCenterLatE7();
    const std::int32_t lonE7 = st.viewer.GetCenterLonE7();
    (void)st.viewer.SaveWaypoint(nw.view(), latE7, lonE7, st.viewer.GetZoom());
    if (st.customPinCount >= st.customPins.size())
    {
        return;
    }
    auto& dst = st.customPins[st.customPinCount++];
    (void)dst.name.assign(nw.view());
    std::array<char, 32U> cBuf{};
    foundation::BufferWriter cw{cBuf};
    WriteCoordPart(cw, latE7, 'N', 'S');
    cw.write("  ");
    WriteCoordPart(cw, lonE7, 'E', 'W');
    (void)dst.coords.assign(cw.view());
    dst.latE7 = latE7;
    dst.lonE7 = lonE7;
    dst.dx = static_cast<std::int16_t>(std::clamp<std::int32_t>(st.panX, -120, 120));
    dst.dy = static_cast<std::int16_t>(std::clamp<std::int32_t>(st.panY, -60, 60));
    g_savedWps.pins = st.customPins;
    g_savedWps.count = st.customPinCount;
    g_savedWps.nextTag = st.nextWpTag;
}

void SyncLiveGnss(DesktopShell& shell, MapsViewState& st, std::uint64_t nowMs,
                  bool recenter) noexcept
{
    const auto& gnss = shell.LiveGnss();
    auto* ctx = shell.LiveContext();
    const std::uint64_t sec = nowMs / 1000ULL;
    if (gnss.hasFix)
    {
        const std::int32_t latE7 = gnss.latMicroDeg * 10;
        const std::int32_t lonE7 = gnss.lonMicroDeg * 10;
        const std::int32_t altM = gnss.altMm / 1000;
        st.viewer.UpdateGpsFix({latE7, lonE7, altM, 5U, sec, true});
        if (recenter)
        {
            st.viewer.SetCenter(latE7, lonE7);
        }
        if (ctx != nullptr && ctx->maps != nullptr)
        {
            api::navigation::GnssFix fix{};
            fix.quality = api::navigation::FixQuality::Fix3D;
            fix.coordinate.latitude_e7 = latE7;
            fix.coordinate.longitude_e7 = lonE7;
            fix.coordinate.altitude_mm = gnss.altMm;
            fix.ground_speed_mm_s = static_cast<std::uint32_t>(gnss.speedCmPerSec) * 10U;
            fix.satellites_used = gnss.satellites;
            fix.satellites_in_view = gnss.satellites;
            fix.hdop_hundredths = 120U;
            ctx->maps->IngestGnssFix(fix, sec, recenter);
        }
    }
    else if (ctx != nullptr && ctx->maps != nullptr)
    {
        st.viewer.ClearGpsFix();
    }
}

void ToggleGpxRecording(DesktopShell& shell) noexcept
{
    auto* ctx = shell.LiveContext();
    if (ctx == nullptr || ctx->maps == nullptr)
    {
        return;
    }
    if (ctx->maps->RecordingMode() == offline_maps::TrackRecordMode::Recording)
    {
        (void)ctx->maps->StopGpxRecording();
    }
    else
    {
        (void)ctx->maps->StartGpxRecording("track");
    }
}

void ExecuteMapOption(DesktopShell& shell, MapsViewState& st, std::uint64_t nowMs) noexcept
{
    if (st.popupCursor == 0U)
    {
        st.panX = 0;
        st.panY = 0;
        SyncLiveGnss(shell, st, nowMs, true);
        (void)st.viewer.CenterOnGps();
        st.tab = kTabMap;
    }
    else if (st.popupCursor == 1U)
    {
        if (shell.LiveContext() != nullptr && shell.LiveContext()->maps != nullptr)
        {
            ToggleGpxRecording(shell);
        }
        st.routeActive = true;
        st.tab = (st.tab == kTabRoute) ? kTabMap : kTabRoute;
    }
    else if (st.popupCursor == 2U)
    {
        AddWaypointAtCenter(st);
    }
    else if (st.popupCursor == 3U)
    {
        st.routeActive = false;
        st.tab = kTabMap;
    }
    else if (st.popupCursor == 4U)
    {
        st.topoLayer = !st.topoLayer;
    }
    else if (st.popupCursor == 5U)
    {
        st.tab = kTabGps;
    }
    st.popupOpen = false;
    shell.SetActiveCursor(0U);
}

void HandleMapOrRouteInput(DesktopShell& shell, MapsViewState& st, const ShellInputEvent& ev,
                           std::uint64_t nowMs) noexcept
{
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        const std::int32_t dx = (ev.key == ShellKey::Left) ? -kPanStepPx : kPanStepPx;
        st.panX += dx;
        st.viewer.PanPixels(dx, 0);
    }
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::int32_t dy = (ev.key == ShellKey::Up) ? -kPanStepPx : kPanStepPx;
        st.panY += dy;
        st.viewer.PanPixels(0, dy);
    }
    else if (ev.key == ShellKey::Enter ||
             (ev.key == ShellKey::Char && (ev.ascii == '+' || ev.ascii == '=')))
    {
        (void)st.viewer.ZoomIn();
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == '-' || ev.ascii == '_'))
    {
        (void)st.viewer.ZoomOut();
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'w' || ev.ascii == 'W'))
    {
        AddWaypointAtCenter(st);
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 't' || ev.ascii == 'T'))
    {
        ToggleGpxRecording(shell);
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'g' || ev.ascii == 'G'))
    {
        st.panX = 0;
        st.panY = 0;
        SyncLiveGnss(shell, st, nowMs, true);
        (void)st.viewer.CenterOnGps();
    }
}

void HandlePinsInput(DesktopShell& shell, MapsViewState& st, const ShellInputEvent& ev) noexcept
{
    const std::size_t seedN = st.liveMode ? 0U : kSeedPins.size();
    const std::size_t total = seedN + st.customPinCount;
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        StepCursor(shell, ev.key, total);
        return;
    }
    if (ev.key != ShellKey::Enter || total == 0U)
    {
        return;
    }
    const std::size_t cur = std::min(shell.ActiveCursor(), total - 1U);
    if (cur < seedN)
    {
        st.panX = kSeedPins[cur].panX, st.panY = kSeedPins[cur].panY;
    }
    else
    {
        const auto& cp = st.customPins[cur - seedN];
        st.viewer.SetCenter(cp.latE7, cp.lonE7), st.panX = 0, st.panY = 0;
        st.hasTarget = true, st.targetLatE7 = cp.latE7, st.targetLonE7 = cp.lonE7;
        st.targetName = cp.name, st.routeActive = true;
    }
    st.tab = kTabMap, shell.SetActiveCursor(0U);
}

} // namespace

void InitMapsView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* st = shell.EmplaceActiveState<MapsViewState>();
    const std::uint64_t sec = nowMs / 1000ULL;
    st->viewer.SetZoom(kSeedZoom);
    st->customPins = g_savedWps.pins, st->customPinCount = g_savedWps.count,
    st->nextWpTag = g_savedWps.nextTag;
    if (shell.LiveGnss().hasFix ||
        (shell.LiveContext() != nullptr && shell.LiveContext()->maps != nullptr))
    {
        st->liveMode = true, st->routeActive = false;
        if (shell.LiveGnss().hasFix)
        {
            SyncLiveGnss(shell, *st, nowMs, true);
            if (auto* m = shell.LiveContext() ? shell.LiveContext()->maps : nullptr)
            {
                st->headingDeg = m->Telemetry().headingDeg;
            }
        }
        else
        {
            st->viewer.SetCenter(0, 0), st->viewer.ClearGpsFix();
        }
        return shell.SetActiveCursor(0U);
    }
    st->routeActive = true;
    st->headingDeg = 34U;
    st->viewer.SetCenter(kSeedLatE7, kSeedLonE7);
    st->viewer.UpdateGpsFix({kSeedLatE7, kSeedLonE7, 156, 4U, sec, true});
    (void)st->viewer.UpsertMeshPin(101U, "K3PL", 557647000, 376331000, -78, sec);
    (void)st->viewer.UpsertMeshPin(102U, "R4MX", 557531000, 376126000, -84, sec);
    (void)st->viewer.SaveWaypoint("Home Base", 557531000, 376126000, kSeedZoom);
    shell.SetActiveCursor(0U);
}

void HandleMapsInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = shell.ActiveStateAs<MapsViewState>();
    if (st == nullptr)
    {
        return;
    }
    if (ev.key == ShellKey::Menu ||
        (ev.key == ShellKey::Char && (ev.ascii == 'o' || ev.ascii == 'O')))
    {
        st->popupOpen = !st->popupOpen;
        st->popupCursor = 0U;
        return;
    }
    if (st->popupOpen)
    {
        const std::size_t n = kMapOptions.size();
        if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        {
            st->popupCursor = (st->popupCursor + (ev.key == ShellKey::Up ? (n - 1U) : 1U)) % n;
        }
        else if (ev.key == ShellKey::Enter)
        {
            ExecuteMapOption(shell, *st, nowMs);
        }
        else if (ev.key == ShellKey::Back || ev.key == ShellKey::Backspace)
        {
            st->popupOpen = false;
        }
        return;
    }
    if (ev.key == ShellKey::Back)
    {
        shell.ReturnHome();
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % kTabCount);
        shell.SetActiveCursor((st->tab == kTabPins) ? 1U : 0U);
    }
    else if (st->tab == kTabMap || st->tab == kTabRoute)
    {
        HandleMapOrRouteInput(shell, *st, ev, nowMs);
    }
    else if (st->tab == kTabPins)
    {
        HandlePinsInput(shell, *st, ev);
    }
    else if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        st->headingDeg = static_cast<std::uint16_t>(
            (st->headingDeg + (ev.key == ShellKey::Right ? 10U : 350U)) % 360U);
    }
}

void BuildMapsNodes(const DesktopShell& shell, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = shell.ActiveStateAs<MapsViewState>();
    if (st == nullptr)
    {
        return;
    }
    if (st->tab == kTabMap || st->tab == kTabRoute)
    {
        BuildMapOrRouteNodes(*st, b, body);
        maps_detail::PatchLiveMapOverlay(shell);
    }
    else if (st->tab == kTabPins)
    {
        BuildPinsTabNodes(shell, *st, b, body);
    }
    else
    {
        BuildGpsTabNodes(*st, b, body);
        maps_detail::PatchLiveMapOverlay(shell);
    }
    if (st->popupOpen)
    {
        AddPopupOverlay(b, body, kMapOptions, st->popupCursor, 4, 168);
    }
}

} // namespace gbx::apps::desktop_shell::views
