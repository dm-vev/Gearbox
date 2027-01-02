// Gearbox6 OS | OfflineMaps | Bounded GPX catalog and viewport geometry.
#pragma once
#include "gbx/Applications/OfflineMaps/MapStorage.hpp"

namespace gbx::apps::offline_maps
{
struct TrackPoint
{
    std::int32_t lat{}, lon{};
    bool segment{};
};

struct GpxTrack
{
    std::array<TrackPoint, 256> points{};
    std::size_t count{};
    std::uint32_t total{};
    foundation::StaticString<128> name{};
    void Add(TrackPoint point) noexcept;
    void Fit(MapTileViewer& viewer) const noexcept;
};

class GpxTrackBrowser
{
public:
    static constexpr std::string_view kDirectory = "/sd/maps/gpx";
    [[nodiscard]] foundation::Status Refresh(IMapStorage& storage) noexcept;
    [[nodiscard]] foundation::Status Load(IMapStorage& storage, std::size_t index,
                                          GpxTrack& target) noexcept;
    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }
    [[nodiscard]] std::string_view Name(std::size_t i) const noexcept
    {
        return i < m_count ? m_names[i].view() : std::string_view{};
    }

private:
    std::array<foundation::StaticString<128>, 64> m_names{};
    std::size_t m_count{};
    GpxTrack m_pending{};
};
} // namespace gbx::apps::offline_maps
