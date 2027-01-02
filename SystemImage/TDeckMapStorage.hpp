// Gearbox6 OS | T-Deck | SD storage and recorder ports for Offline Maps.
#pragma once
#include "TDeckStorageClock.hpp"
#include "gbx/Applications/OfflineMaps/MapLiveOverlay.hpp"

namespace gbx::system_image
{
class TDeckMapStorage final : public apps::offline_maps::IMapStorage,
                              public apps::offline_maps::IGpxTrackSink
{
public:
    explicit TDeckMapStorage(TDeckStorageClock& clock) noexcept
        : m_clock(clock)
    {
    }
    ~TDeckMapStorage() noexcept override { (void)EndTrack(); }
    [[nodiscard]] foundation::Expected<bool>
    Next(std::string_view dir, std::uint64_t& cookie,
         apps::offline_maps::MapFile& out) noexcept override;
    [[nodiscard]] foundation::Expected<std::size_t>
    ReadAt(std::string_view path, std::uint64_t offset,
           std::span<std::uint8_t> out) noexcept override;
    [[nodiscard]] foundation::Status
    WriteFile(std::string_view path, std::span<const std::uint8_t> data) noexcept override;
    [[nodiscard]] foundation::Status BeginTrack(std::string_view name) noexcept override;
    [[nodiscard]] foundation::Status
    AppendTrackPoint(const apps::offline_maps::GpsFix& fix) noexcept override;
    [[nodiscard]] foundation::Status EndTrack() noexcept override;

private:
    [[nodiscard]] foundation::Status AppendRaw(std::string_view text) noexcept;
    TDeckStorageClock& m_clock;
    kernel::virtual_file_system::VfsDescriptor m_fd{
        kernel::virtual_file_system::kInvalidVfsDescriptor};
    std::uint64_t m_offset{};
};
} // namespace gbx::system_image
