/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   IpcRuntime.cpp
 *
 * Unattached World1 IPC runtime stubs for Channel, PulseSender/PulseReceiver,
 * and ServiceDirectory. Validates handles and arguments locally before
 * returning NotSupported when no kernel syscall backend is attached.
 */

#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/PulseReceiver.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"

namespace gbx::api::ipc
{

namespace
{

[[nodiscard]] foundation::Status UnattachedIpcCall() noexcept
{
    return foundation::Status{foundation::StatusCode::NotSupported};
}

} // namespace

// Channel unattached kernel call gates

foundation::Expected<Channel::ConnectedPair>
Channel::create_pair(const ChannelOptions& options) noexcept
{
    const foundation::Status validSt = options.validate();
    if (!validSt.is_ok())
    {
        return foundation::unexpected(validSt);
    }
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Status Channel::send(const MessageHeader&, std::span<const std::uint8_t>,
                                 std::span<const TransferredHandleDescriptor>) const noexcept
{
    if (!is_valid())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    return UnattachedIpcCall();
}

foundation::Status
Channel::send_vectored(const MessageHeader&, std::span<const foundation::ConstScatterBuffer>,
                       std::span<const TransferredHandleDescriptor>) const noexcept
{
    if (!is_valid())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    return UnattachedIpcCall();
}

foundation::Expected<ReceivedChannelPacket> Channel::receive(std::span<std::uint8_t>,
                                                             std::span<system::DescriptorHandle>,
                                                             ChannelReadMode) const noexcept
{
    if (!is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Expected<ChannelStats> Channel::query_stats() const noexcept
{
    if (!is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Status Channel::signal_peer(system::SignalMask, system::SignalMask) const noexcept
{
    if (!is_valid())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    return UnattachedIpcCall();
}

// PulseSender / PulseReceiver unattached kernel call gates

foundation::Status PulseSender::send(const Pulse&) const noexcept
{
    if (!is_valid())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    return UnattachedIpcCall();
}

foundation::Expected<PulseReceiver> PulseReceiver::create(std::uint32_t capacity_pulses) noexcept
{
    if (capacity_pulses == 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Expected<Pulse> PulseReceiver::try_pop() const noexcept
{
    if (!is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Expected<Pulse> PulseReceiver::wait_next(foundation::Deadline) const noexcept
{
    if (!is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Expected<PulseQueueStats> PulseReceiver::query_stats() const noexcept
{
    if (!is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    return foundation::unexpected(UnattachedIpcCall());
}

// ServiceRegistrationLease / ServiceAvailabilityWatcher / ServiceDirectory

foundation::Status ServiceRegistrationLease::report_heartbeat(ServiceHealthState) const noexcept
{
    if (!is_active())
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    return UnattachedIpcCall();
}

foundation::Status ServiceRegistrationLease::unregister() noexcept
{
    if (!control_handle_.is_valid())
    {
        lease_id_ = ServiceLeaseId{};
        return foundation::Status::ok();
    }
    const foundation::Status closeSt = control_handle_.reset();
    lease_id_ = ServiceLeaseId{};
    return closeSt;
}

foundation::Expected<ServiceAvailabilityEvent>
ServiceAvailabilityWatcher::try_next_event() const noexcept
{
    if (!is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Expected<ServiceDirectory> ServiceDirectory::connect(foundation::Deadline) noexcept
{
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Expected<ServiceRegistrationLease>
ServiceDirectory::register_service(const ServiceRegistrationConfig& config,
                                   system::BorrowedHandle server_endpoint) const noexcept
{
    if (!is_connected() || !server_endpoint.is_valid())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (const foundation::Status cfgSt = config.validate(); !cfgSt.is_ok())
    {
        return foundation::unexpected(cfgSt);
    }
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Expected<system::DescriptorHandle>
ServiceDirectory::connect_service(std::string_view service_name, ServiceVersion,
                                  foundation::Deadline) const noexcept
{
    if (!is_connected())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (service_name.empty())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return foundation::unexpected(UnattachedIpcCall());
}

foundation::Expected<ServiceDirectoryRecord>
ServiceDirectory::lookup_service(std::string_view service_name) const noexcept
{
    if (!is_connected())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    if (service_name.empty())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return foundation::unexpected(UnattachedIpcCall());
}

} // namespace gbx::api::ipc
