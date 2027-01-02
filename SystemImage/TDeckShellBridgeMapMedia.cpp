/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeMapMedia.cpp
 *
 * Concrete zero-heap adapters for `maps` (`/sd/maps/osm/` `.gbt`, `/sd/tracks/`
 * GPX, GNSS telemetry) and `media` (`/sd/music/`, `/sd/recordings/`, I2S TX/RX,
 * live RMS VU meter).
 */

#include "TDeckAudioProbe.hpp"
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
namespace vfs_ns = gbx::kernel::virtual_file_system;
namespace ds = gbx::apps::desktop_shell;

constexpr std::size_t AlignUp16(std::size_t n) noexcept
{
    return (n + 15U) & ~static_cast<std::size_t>(15U);
}

void AppendSignedI32(fnd::StaticString<96U>& dst, std::int32_t value) noexcept
{
    if (value < 0)
    {
        (void)dst.append_char('-');
        const auto mag = static_cast<std::uint64_t>(-static_cast<std::int64_t>(value));
        (void)dst.append_unsigned(mag);
        return;
    }
    (void)dst.append_unsigned(static_cast<std::uint64_t>(value));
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

class VfsGpxTrackSink final : public apps::offline_maps::IGpxTrackSink
{
public:
    explicit VfsGpxTrackSink(TDeckStorageClock& sc) noexcept
        : m_sc(sc)
    {
    }
    fnd::Status BeginTrack(std::string_view trackName) noexcept override
    {
        fnd::StaticString<96U> path{};
        if (!path.assign("/sd/tracks/") || !path.append(trackName) || !path.append(".gpx"))
        {
            return fnd::StatusCode::PathTooLong;
        }
        const auto fd =
            m_sc.Vfs().Open(path.view(), GBX_OPEN_WRITE | GBX_OPEN_CREATE | GBX_OPEN_TRUNCATE,
                            VfsStorageFileAdapter::SystemCaller());
        if (!fd.has_value())
        {
            return fd.error();
        }
        m_fd = fd.value();
        m_offset = 0ULL;
        constexpr std::string_view kHdr{"<gpx version=\"1.1\"><trk><trkseg>\n"};
        return AppendRaw(kHdr);
    }
    fnd::Status AppendTrackPoint(const apps::offline_maps::GpsFix& fix) noexcept override
    {
        if (m_fd == vfs_ns::kInvalidVfsDescriptor)
        {
            return fnd::StatusCode::InvalidState;
        }
        fnd::StaticString<96U> pt{};
        (void)pt.assign("<trkpt lat=\"");
        AppendSignedI32(pt, fix.latE7);
        (void)pt.append("\" lon=\"");
        AppendSignedI32(pt, fix.lonE7);
        (void)pt.append("\"/>\n");
        return AppendRaw(pt.view());
    }
    fnd::Status EndTrack() noexcept override
    {
        if (m_fd == vfs_ns::kInvalidVfsDescriptor)
        {
            return fnd::Status::ok();
        }
        (void)AppendRaw("</trkseg></trk></gpx>\n");
        (void)m_sc.Vfs().Close(m_fd, VfsStorageFileAdapter::SystemCaller().processId);
        m_fd = vfs_ns::kInvalidVfsDescriptor;
        return fnd::Status::ok();
    }

private:
    fnd::Status AppendRaw(std::string_view text) noexcept
    {
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        const auto bytes = std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
        const auto w = m_sc.Vfs().Write(m_fd, caller.processId, m_offset, bytes);
        if (!w.has_value())
        {
            return w.error();
        }
        m_offset += w.value();
        return fnd::Status::ok();
    }
    TDeckStorageClock& m_sc;
    vfs_ns::VfsDescriptor m_fd{vfs_ns::kInvalidVfsDescriptor};
    std::uint64_t m_offset{0ULL};
};

class PumpMediaAudioPort final : public apps::media_player::IMediaAudioPort
{
public:
    PumpMediaAudioPort(TDeckStorageClock& sc, TDeckRadioAudioPump& ra) noexcept
        : m_sc(sc)
        , m_ra(ra)
    {
    }
    fnd::Expected<std::size_t>
    ListAudioDirectory(std::string_view dir,
                       std::span<apps::media_player::MediaLibraryFile> out) noexcept override
    {
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        std::size_t count = 0U;
        std::uint64_t cookie = 0ULL;
        while (count < out.size())
        {
            GbxDirectoryEntry e{};
            const auto ok = m_sc.Vfs().ReadDir(dir, cookie, e, caller);
            if (!ok.has_value() || !ok.value())
            {
                break;
            }
            if (e.type != GBX_NODE_DIRECTORY)
            {
                auto& file = out[count];
                const std::string_view name{e.name, e.name_length};
                if (file.path.assign(dir) && (dir.ends_with('/') || file.path.append_char('/')) &&
                    file.path.append(name))
                {
                    file.durationMs = m_ra.AudioDurationMs(file.path.view());
                    if (file.durationMs)
                    {
                        (void)file.title.assign(name);
                        ++count;
                    }
                }
            }
            cookie = e.next_cookie;
        }
        return count;
    }
    std::uint64_t QuerySdFreeBytes() const noexcept override
    {
        const auto st = m_sc.Vfs().StatFs("/sd", VfsStorageFileAdapter::SystemCaller());
        return st.has_value() ? st->freeBytes : 0ULL;
    }
    fnd::Status StartPlayback(std::string_view path, std::uint32_t posMs) noexcept override
    {
        return m_ra.StartPlayback(path, posMs);
    }
    fnd::Status PausePlayback() noexcept override { return m_ra.PausePlayback(); }
    fnd::Status StopPlayback() noexcept override { return m_ra.StopPlayback(); }
    fnd::Status SetOutputVolume(std::uint8_t percent, bool muted) noexcept override
    {
        return m_ra.SetOutputVolume(percent, muted);
    }
    fnd::Status SetEqBandGainDb(std::size_t band, std::int8_t gainDb) noexcept override
    {
        return m_ra.SetEqBandGainDb(band, gainDb);
    }
    fnd::Status StartRecording(std::string_view outputPath) noexcept override
    {
        return m_ra.StartRecording(outputPath);
    }
    fnd::Status StopRecording() noexcept override { return m_ra.StopRecording(); }

private:
    TDeckStorageClock& m_sc;
    TDeckRadioAudioPump& m_ra;
};

} // namespace

std::uint32_t TDeckRadioAudioPump::AudioDurationMs(std::string_view path) noexcept
{
    const auto codec = DetectCodec(path);
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto stat = m_storageClock.Vfs().Stat(path, caller);
    if (!stat.has_value() || codec == ActiveAudioCodec::None)
    {
        return 0U;
    }
    const auto fd = m_storageClock.Vfs().Open(path, GBX_OPEN_READ, caller);
    if (!fd.has_value())
    {
        return 0U;
    }
    environment::audio_mixer_service::FlacDecoder metadata{};
    detail::AudioProbe probe(m_storageClock, *fd, stat->sizeBytes, m_encoded);
    const bool valid = probe.Parse(codec, 0U, metadata, true);
    (void)m_storageClock.Vfs().Close(*fd, caller.processId);
    return valid ? probe.DurationMs() : 0U;
}

struct ShellBridgeMapMediaState
{
    TDeckLiveServices& services;
    TDeckRadioAudioPump& radioAudio;

    VfsGbtTileReader tileReader;
    VfsGpxTrackSink gpxSink;
    PumpMediaAudioPort mediaPort;

    apps::offline_maps::MapTileViewer mapViewer{};
    apps::media_player::MediaDeckModel mediaDeck{};

    apps::offline_maps::MapLiveOverlay maps;
    apps::media_player::MediaLiveAudioBinding media;

    explicit ShellBridgeMapMediaState(ShellBridgeDeps& d) noexcept
        : services(d.services)
        , radioAudio(d.radioAudio)
        , tileReader(d.storageClock)
        , gpxSink(d.storageClock)
        , mediaPort(d.storageClock, d.radioAudio)
        , maps(mapViewer, &tileReader, &gpxSink)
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
    if (fixSample.has_value() && fixSample->valid)
    {
        api::navigation::GnssFix fix{};
        fix.quality = api::navigation::FixQuality::Fix3D;
        fix.coordinate.latitude_e7 = fixSample->position.latE7;
        fix.coordinate.longitude_e7 = fixSample->position.lonE7;
        fix.coordinate.altitude_mm = fixSample->position.altMm;
        fix.satellites_used = fixSample->satellitesUsed;
        fix.hdop_hundredths = fixSample->hdopHundredths;
        mm.maps.IngestGnssFix(fix, nowMs / 1000ULL, false);
    }
    const auto rms =
        static_cast<std::int16_t>(std::min<std::uint16_t>(mm.radioAudio.LastRmsLevel(), 32767U));
    const std::array<std::int16_t, 1U> sample{{rms}};
    (void)mm.media.FeedPcmSamples(sample, static_cast<std::uint32_t>(nowMs & 0xFFFFFFFFULL));
}

} // namespace detail
} // namespace gbx::system_image
