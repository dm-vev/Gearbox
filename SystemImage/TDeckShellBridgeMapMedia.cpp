/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeMapMedia.cpp
 *
 * Concrete zero-heap adapters for `maps` (`/sd/maps/osm/` `.gbt`, `/sd/maps/gpx/`
 * GPX, GNSS telemetry) and `media` (`/sd/music/`, `/sd/recordings/`, I2S TX/RX,
 * live RMS VU meter).
 */

#include "TDeckAudioProbe.hpp"
#include "TDeckMapStorage.hpp"
#include "TDeckMediaPort.hpp"
#include "TDeckShellBridge.hpp"

#include <algorithm>
#include <array>
#include <new>

#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"
#include "gbx/Applications/OfflineMaps/MapLiveOverlay.hpp"

namespace gbx::system_image
{
namespace
{

namespace fnd = gbx::foundation;
namespace ds = gbx::apps::desktop_shell;

constexpr std::size_t AlignUp16(std::size_t n) noexcept
{
    return (n + 15U) & ~static_cast<std::size_t>(15U);
}

class VfsGbtTileReader final : public apps::offline_maps::IGbtTileReader
{
public:
    explicit VfsGbtTileReader(TDeckStorageClock& sc) noexcept
        : m_sc(sc)
    {
    }
    bool HasTileArchive() const noexcept override
    {
        return m_sc.Vfs().Stat("/sd/maps/osm", VfsStorageFileAdapter::SystemCaller()).has_value();
    }
    bool ReadTileRow(std::uint8_t zoom, std::uint32_t tileX, std::uint32_t tileY,
                     std::uint16_t rowY, std::span<std::uint16_t> outRow) noexcept override
    {
        fnd::StaticString<96U> path{};
        if (!path.assign("/sd/maps/osm/") || !path.append_unsigned(zoom) ||
            !path.append_char('/') || !path.append_unsigned(tileX) || !path.append_char('_') ||
            !path.append_unsigned(tileY) || !path.append(".gbt"))
        {
            return false;
        }
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        const auto fd = m_sc.Vfs().Open(path.view(), GBX_OPEN_READ, caller);
        if (!fd.has_value())
        {
            return false;
        }
        const std::uint64_t rowOff =
            static_cast<std::uint64_t>(rowY) * 256U * sizeof(std::uint16_t);
        const auto dst = std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(outRow.data()),
                                                 outRow.size_bytes());
        const auto n = m_sc.Vfs().Read(fd.value(), caller.processId, rowOff, dst);
        (void)m_sc.Vfs().Close(fd.value(), caller.processId);
        return n.has_value() && (n.value() == dst.size());
    }

private:
    TDeckStorageClock& m_sc;
};

} // namespace

std::uint32_t TDeckRadioAudioPump::AudioDurationMs(std::string_view path) noexcept
{
    apps::media_player::MediaLibraryFile file{};
    return file.path.assign(path) && ProbeFile(file) ? file.durationMs : 0U;
}

bool TDeckRadioAudioPump::ProbeFile(apps::media_player::MediaLibraryFile& file) noexcept
{
    const auto path = file.path.view();
    const auto codec = DetectCodec(path);
    if (codec == ActiveAudioCodec::None)
        return false;
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto stat = m_storageClock.Vfs().Stat(path, caller);
    if (!stat)
        return false;
    const auto fd = m_storageClock.Vfs().Open(path, GBX_OPEN_READ, caller);
    if (!fd)
        return false;
    environment::audio_mixer_service::FlacDecoder metadata{};
    detail::AudioProbe probe(m_storageClock, *fd, stat->sizeBytes, m_encoded);
    const bool valid = probe.Parse(codec, 0U, metadata, true) && probe.DurationMs() != 0U;
    if (valid)
        probe.ReadTags(codec, file);
    (void)m_storageClock.Vfs().Close(*fd, caller.processId);
    return valid;
}

apps::media_player::AudioProgress TDeckRadioAudioPump::Progress() const noexcept
{
    const auto ms =
        m_rateHz && m_channels ? (m_trackSamples / m_channels) * 1000ULL / m_rateHz : 0ULL;
    return {static_cast<std::uint32_t>(std::min<std::uint64_t>(m_startMs + ms, UINT32_MAX)),
            static_cast<std::uint32_t>(m_wavWriter.DurationMs()),
            m_lastRmsLevel,
            m_playing,
            m_recording,
            m_playStatus,
            m_recordStatus};
}

struct ShellBridgeMapMediaState
{
    TDeckLiveServices& services;
    TDeckRadioAudioPump& radioAudio;

    VfsGbtTileReader tileReader;
    TDeckMapStorage mapStorage;
    detail::PumpMediaAudioPort mediaPort;

    apps::offline_maps::MapTileViewer mapViewer{};
    apps::media_player::MediaDeckModel mediaDeck{};

    apps::offline_maps::MapLiveOverlay maps;
    apps::media_player::MediaLiveAudioBinding media;

    explicit ShellBridgeMapMediaState(ShellBridgeDeps& d) noexcept
        : services(d.services)
        , radioAudio(d.radioAudio)
        , tileReader(d.storageClock)
        , mapStorage(d.storageClock)
        , mediaPort(d.storageClock, d.radioAudio)
        , maps(mapViewer, &tileReader, &mapStorage, &mapStorage)
        , media(mediaDeck, mediaPort)
    {
    }
};

namespace detail
{

std::size_t MapMediaBridgeRequiredBytes() noexcept
{
    return AlignUp16(sizeof(ShellBridgeMapMediaState));
}

ShellBridgeMapMediaState* PlacementInitMapMediaBridge(std::span<std::uint8_t> arena,
                                                      ShellBridgeDeps& deps) noexcept
{
    return (arena.size() >= sizeof(ShellBridgeMapMediaState)) ? new (arena.data())
                                                                    ShellBridgeMapMediaState(deps)
                                                              : nullptr;
}

void PopulateMapMediaBridgeContext(ShellBridgeMapMediaState& mm,
                                   ds::DesktopShellLiveContext& ctx) noexcept
{
    ctx.maps = &mm.maps;
    ctx.media = &mm.media;
}

void DestroyMapMediaBridge(ShellBridgeMapMediaState* mm) noexcept
{
    if (mm != nullptr)
    {
        mm->~ShellBridgeMapMediaState();
    }
}

void RefreshMapMediaBridgeState(ShellBridgeMapMediaState& mm, std::uint64_t nowMs) noexcept
{
    const auto fixSample = mm.services.Navigation().LatestFix();
    if (fixSample.has_value() && fixSample->valid &&
        mm.services.Navigation().EvaluateFreshness(nowMs) ==
            environment::navigation_service::FixFreshness::Fresh)
    {
        api::navigation::GnssFix fix{};
        fix.quality = fixSample->position.hasAltitude ? api::navigation::FixQuality::Fix3D
                                                      : api::navigation::FixQuality::Fix2D;
        fix.coordinate.latitude_e7 = fixSample->position.latE7;
        fix.coordinate.longitude_e7 = fixSample->position.lonE7;
        fix.coordinate.altitude_mm = fixSample->position.altMm;
        fix.satellites_used = fixSample->satellitesUsed;
        fix.hdop_hundredths = fixSample->hdopHundredths;
        mm.maps.IngestGnssFix(fix, fixSample->fixTimestampMs / 1000ULL, false);
    }
    mm.media.Refresh();
}

} // namespace detail
} // namespace gbx::system_image
