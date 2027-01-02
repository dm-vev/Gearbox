// Gearbox6 OS | OfflineMaps | Portable SD data access, implemented by the system bridge.
#pragma once

#include "gbx/Applications/OfflineMaps/MapTileViewer.hpp"

namespace gbx::apps::offline_maps
{
struct MapFile
{
    foundation::StaticString<128> name{};
    std::uint64_t size{};
    bool directory{};
};

class IMapStorage
{
public:
    virtual ~IMapStorage() noexcept = default;
    [[nodiscard]] virtual foundation::Expected<bool>
    Next(std::string_view dir, std::uint64_t& cookie, MapFile& out) noexcept = 0;
    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadAt(std::string_view path, std::uint64_t offset, std::span<std::uint8_t> out) noexcept = 0;
    [[nodiscard]] virtual foundation::Status
    WriteFile(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;
};

[[nodiscard]] foundation::Expected<std::uint64_t> TileCacheBytes(IMapStorage& storage) noexcept;

class MapPinStorage
{
public:
    static constexpr std::string_view kPath = "/sd/maps/pins.json";
    [[nodiscard]] foundation::Status Load(IMapStorage& storage, MapTileViewer& viewer) noexcept;
    [[nodiscard]] foundation::Status Save(IMapStorage& storage,
                                          const MapTileViewer& viewer) noexcept;

private:
    std::array<char, 4096> m_buffer{};
    std::array<Waypoint, MapTileViewer::kMaxWaypoints> m_pending{};
};
} // namespace gbx::apps::offline_maps
