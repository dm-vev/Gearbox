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
        st.Viewer().UpdateGpsFix({latE7, lonE7, altM, 5U, sec, true});
        if (recenter)
        {
            st.Viewer().SetCenter(latE7, lonE7);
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
        st.Viewer().ClearGpsFix();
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
    st.popupOpen = false;
    if (st.liveMode && st.tab == kTabPins)
    {
        if (st.popupCursor == 4)
            BrowseTracks(shell, st);
        else
            PinAction(shell, st, st.popupCursor);
        return;
    }
    if (st.popupCursor == 0U)
    {
        st.panX = 0;
        st.panY = 0;
        SyncLiveGnss(shell, st, nowMs, true);
        (void)st.Viewer().CenterOnGps();
        st.tab = kTabMap;
    }
    else if (st.popupCursor == 1U)
    {
        st.routeActive = st.tab != kTabRoute;
        st.tab = (st.tab == kTabRoute) ? kTabMap : kTabRoute;
    }
    else if (st.popupCursor == 2U)
    {
        PinAction(shell, st, 0);
    }
    else if (st.popupCursor == 3U)
    {
        st.routeActive = false;
        st.hasTarget = false;
        st.track.count = 0;
        st.tab = kTabMap;
    }
    else if (st.popupCursor == 4U)
    {
        if (st.liveMode)
            BrowseTracks(shell, st);
        else
            st.topoLayer = !st.topoLayer;
    }
    else if (st.popupCursor == 5U)
    {
        if (st.liveMode)
            RefreshCache(st);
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
        st.Viewer().PanPixels(dx, 0);
    }
    else if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::int32_t dy = (ev.key == ShellKey::Up) ? -kPanStepPx : kPanStepPx;
        st.panY += dy;
        st.Viewer().PanPixels(0, dy);
    }
    else if (ev.key == ShellKey::Enter ||
             (ev.key == ShellKey::Char && (ev.ascii == '+' || ev.ascii == '=')))
    {
        (void)st.Viewer().ZoomIn();
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == '-' || ev.ascii == '_'))
    {
        (void)st.Viewer().ZoomOut();
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'w' || ev.ascii == 'W'))
    {
        PinAction(shell, st, 0);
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
        (void)st.Viewer().CenterOnGps();
    }
}

} // namespace

void InitMapsView(DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    auto* st = shell.EmplaceActiveState<MapsViewState>();
    const std::uint64_t sec = nowMs / 1000ULL;
    auto* ctx = shell.LiveContext();
    if (ctx || shell.LiveGnss().hasFix)
    {
        st->liveMode = true;
        if (ctx && ctx->maps)
        {
            st->active = &ctx->maps->Viewer();
            st->storage = ctx->maps->Storage();
        }
        st->Viewer().SetZoom(kSeedZoom);
        if (st->storage)
        {
            st->pinsReady = st->pins.Load(*st->storage, st->Viewer()).is_ok();
            RefreshCache(*st);
        }
        if (!st->pinsReady)
            st->notice = "Waypoint storage unavailable";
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
            st->Viewer().SetCenter(0, 0), st->Viewer().ClearGpsFix();
        }
        return shell.SetActiveCursor(0U);
    }
    st->Viewer().SetZoom(kSeedZoom);
    st->routeActive = true;
    st->headingDeg = 34U;
    st->Viewer().SetCenter(kSeedLatE7, kSeedLonE7);
    st->Viewer().UpdateGpsFix({kSeedLatE7, kSeedLonE7, 156, 4U, sec, true});
    (void)st->Viewer().UpsertMeshPin(101U, "K3PL", 557647000, 376331000, -78, sec);
    (void)st->Viewer().UpsertMeshPin(102U, "R4MX", 557531000, 376126000, -84, sec);

    shell.SetActiveCursor(0U);
}

void HandleMapsInput(DesktopShell& shell, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = shell.ActiveStateAs<MapsViewState>();
    if (st == nullptr)
    {
        return;
    }
    if (st->browsing || st->editing || st->confirmDelete)
        return HandleMapDialog(shell, *st, ev);
    if (ev.key == ShellKey::Menu ||
        (ev.key == ShellKey::Char && (ev.ascii == 'o' || ev.ascii == 'O')))
    {
        st->popupOpen = !st->popupOpen;
        st->popupCursor = 0U;
        return;
    }
    if (st->popupOpen)
    {
        const std::size_t n = st->Options().size();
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
    if (st->liveMode && ev.key == ShellKey::Char && (ev.ascii == 'p' || ev.ascii == 'P'))
        return BrowseTracks(shell, *st);
    if (ev.key == ShellKey::Back)
    {
        shell.ReturnHome();
        return;
    }
    if (ev.key == ShellKey::Tab)
    {
        st->tab = static_cast<std::uint8_t>((st->tab + 1U) % kTabCount);
        shell.SetActiveCursor((!st->liveMode && st->tab == kTabPins) ? 1U : 0U);
        st->notice = {};
    }
    else if (st->tab == kTabMap || st->tab == kTabRoute)
    {
        HandleMapOrRouteInput(shell, *st, ev, nowMs);
    }
    else if (st->tab == kTabPins)
    {
        HandlePinsInput(shell, *st, ev);
    }
    else if (!st->liveMode && (ev.key == ShellKey::Left || ev.key == ShellKey::Right))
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
    if (st->browsing || st->editing || st->confirmDelete)
        return BuildMapDialog(shell, *st, b, body);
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
        AddPopupOverlay(b, body, st->Options(), st->popupCursor, 4, 168);
    }
}

} // namespace gbx::apps::desktop_shell::views
