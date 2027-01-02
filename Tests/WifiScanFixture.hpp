// Synthetic asynchronous station provider for host verification.
#pragma once
#include "gbx/Environment/NetworkManager/WifiNetworkController.hpp"

struct WifiScanFixture
{
    using Entry = gbx::api::networking::WifiScanEntry;
    using Status = gbx::foundation::Status;
    using Code = gbx::foundation::StatusCode;
    std::array<Entry, 4> entries{};
    std::uint16_t size{};
    std::uint16_t position{};
    unsigned finishes{};
    bool ready{};
    bool fail{};

    gbx::environment::network_manager::WifiScanProvider Provider() noexcept
    {
        return {this,
                [](void* ptr) noexcept
                {
                    static_cast<WifiScanFixture*>(ptr)->position = 0;
                    return Status::ok();
                },
                [](void* ptr) noexcept -> gbx::foundation::Expected<std::uint16_t>
                {
                    const auto& self = *static_cast<WifiScanFixture*>(ptr);
                    if (!self.ready)
                    {
                        return gbx::foundation::unexpected(Status{Code::WouldBlock});
                    }
                    return self.size;
                },
                [](void* ptr, Entry& out) noexcept -> Status
                {
                    auto& self = *static_cast<WifiScanFixture*>(ptr);
                    if (self.fail || self.position >= self.entries.size())
                    {
                        return Code::HardwareFault;
                    }
                    out = self.entries[self.position++];
                    return Status::ok();
                },
                [](void* ptr) noexcept { ++static_cast<WifiScanFixture*>(ptr)->finishes; }};
    }
};
