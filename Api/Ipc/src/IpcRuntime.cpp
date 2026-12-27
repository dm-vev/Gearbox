/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   IpcRuntime.cpp
 *
 * World1 IPC runtime dispatching Channel, PulseSender, PulseReceiver, and
 * ServiceDirectory operations through registered SystemRuntimeHooks (returning
 * NotSupported when no kernel syscall backend is attached).
 */

#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/PulseReceiver.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/System/SystemRuntimeHooks.hpp"

namespace gbx::api::ipc
{

namespace
{

using foundation::Deadline;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;
using system::DescriptorHandle;
using system::Hi32;
using system::kInvalidRawHandle;
using system::Lo32;
using system::RawHandleValue;
using system::SystemCallFrame;

[[nodiscard]] Status DispatchIpc(std::uint32_t op, std::uint32_t flags, std::uintptr_t a0 = 0U,
                                 std::uintptr_t a1 = 0U, std::uintptr_t a2 = 0U,
                                 std::uintptr_t a3 = 0U, std::uintptr_t a4 = 0U,
                                 std::uintptr_t a5 = 0U, std::uintptr_t* out0 = nullptr,
                                 std::uintptr_t* out1 = nullptr) noexcept
{
    return system::DispatchSystemCall(SystemCallFrame{op, flags, a0, a1, a2, a3, a4, a5}, out0,
                                      out1);
}

[[nodiscard]] std::uint64_t DeadlineNs(Deadline dl) noexcept
{
    return dl.is_infinite() ? 0xFFFFFFFFFFFFFFFFULL : dl.absolute_nanoseconds();
}

} // namespace

// Channel kernel call gates

Expected<Channel::ConnectedPair> Channel::create_pair(const ChannelOptions& options) noexcept
{
    const Status validSt = options.validate();
    if (!validSt.is_ok())
    {
        return unexpected(validSt);
    }
    std::uintptr_t raw0 = 0U;
    std::uintptr_t raw1 = 0U;
    const Status st =
        DispatchIpc(system::syscall_op::kChannelCreatePair, 0U,
                    reinterpret_cast<std::uintptr_t>(&options), 0U, 0U, 0U, 0U, 0U, &raw0, &raw1);
    if (!st.is_ok())
    {
        return unexpected(st);
    }
    if (raw0 == kInvalidRawHandle || raw1 == kInvalidRawHandle)
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    return ConnectedPair{Channel{DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(raw0))},
                         Channel{DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(raw1))}};
}

Status Channel::send(const MessageHeader& header, std::span<const std::uint8_t> payload,
                     std::span<const TransferredHandleDescriptor> handles) const noexcept
{
    if (!is_valid())
    {
        return Status{StatusCode::InvalidHandle};
    }
    return DispatchIpc(system::syscall_op::kChannelSendAsync, 0U, handle_.raw_value(),
                       reinterpret_cast<std::uintptr_t>(&header),
                       reinterpret_cast<std::uintptr_t>(payload.data()), payload.size(),
                       reinterpret_cast<std::uintptr_t>(handles.data()), handles.size());
}

Status Channel::send_vectored(const MessageHeader& header,
                              std::span<const foundation::ConstScatterBuffer> segments,
                              std::span<const TransferredHandleDescriptor> handles) const noexcept
{
    if (!is_valid())
    {
        return Status{StatusCode::InvalidHandle};
    }
    return DispatchIpc(system::syscall_op::kChannelSendAsync, 1U, handle_.raw_value(),
                       reinterpret_cast<std::uintptr_t>(&header),
                       reinterpret_cast<std::uintptr_t>(segments.data()), segments.size(),
                       reinterpret_cast<std::uintptr_t>(handles.data()), handles.size());
}

Expected<ReceivedChannelPacket> Channel::receive(std::span<std::uint8_t> out_payload,
                                                 std::span<DescriptorHandle> out_handles,
                                                 ChannelReadMode read_mode) const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    ReceivedChannelPacket packet{};
    const Status st =
        DispatchIpc(system::syscall_op::kChannelReceive, static_cast<std::uint32_t>(read_mode),
                    handle_.raw_value(), reinterpret_cast<std::uintptr_t>(&packet),
                    reinterpret_cast<std::uintptr_t>(out_payload.data()), out_payload.size(),
                    reinterpret_cast<std::uintptr_t>(out_handles.data()), out_handles.size());
    return st.is_ok() ? Expected<ReceivedChannelPacket>{packet} : unexpected(st);
}

Expected<ChannelStats> Channel::query_stats() const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    ChannelStats stats{};
    const Status st = DispatchIpc(system::syscall_op::kChannelReceive, 0x10U, handle_.raw_value(),
                                  reinterpret_cast<std::uintptr_t>(&stats));
    return st.is_ok() ? Expected<ChannelStats>{stats} : unexpected(st);
}

Status Channel::signal_peer(system::SignalMask clear_mask,
                            system::SignalMask set_mask) const noexcept
{
    if (!is_valid())
    {
        return Status{StatusCode::InvalidHandle};
    }
    return DispatchIpc(system::syscall_op::kObjectSignalPeer, 0U, handle_.raw_value(),
                       clear_mask.bits(), set_mask.bits());
}

// PulseSender / PulseReceiver kernel call gates

Status PulseSender::send(const Pulse& pulse) const noexcept
{
    if (!is_valid())
    {
        return Status{StatusCode::InvalidHandle};
    }
    return DispatchIpc(system::syscall_op::kChannelSendPulse, 0U, handle_.raw_value(),
                       reinterpret_cast<std::uintptr_t>(&pulse));
}

Expected<PulseReceiver> PulseReceiver::create(std::uint32_t capacity_pulses) noexcept
{
    if (capacity_pulses == 0U)
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    std::uintptr_t raw = 0U;
    const Status st =
        DispatchIpc(system::syscall_op::kPortCreate, 0U, capacity_pulses, 0U, 0U, 0U, 0U, 0U, &raw);
    if (!st.is_ok())
    {
        return unexpected(st);
    }
    if (raw == kInvalidRawHandle)
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    return PulseReceiver{DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(raw))};
}

Expected<Pulse> PulseReceiver::try_pop() const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    Pulse pulse{};
    const Status st = DispatchIpc(system::syscall_op::kChannelReceive, 0x20U, handle_.raw_value(),
                                  reinterpret_cast<std::uintptr_t>(&pulse));
    return st.is_ok() ? Expected<Pulse>{pulse} : unexpected(st);
}

Expected<Pulse> PulseReceiver::wait_next(Deadline deadline) const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    Pulse pulse{};
    const std::uint64_t ns = DeadlineNs(deadline);
    const Status st = DispatchIpc(system::syscall_op::kChannelReceive, 0x21U, handle_.raw_value(),
                                  reinterpret_cast<std::uintptr_t>(&pulse), Lo32(ns), Hi32(ns));
    return st.is_ok() ? Expected<Pulse>{pulse} : unexpected(st);
}

Expected<PulseQueueStats> PulseReceiver::query_stats() const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    PulseQueueStats stats{};
    const Status st = DispatchIpc(system::syscall_op::kChannelReceive, 0x22U, handle_.raw_value(),
                                  reinterpret_cast<std::uintptr_t>(&stats));
    return st.is_ok() ? Expected<PulseQueueStats>{stats} : unexpected(st);
}

// ServiceRegistrationLease / ServiceAvailabilityWatcher / ServiceDirectory

Status ServiceRegistrationLease::report_heartbeat(ServiceHealthState current_health) const noexcept
{
    if (!is_active())
    {
        return Status{StatusCode::InvalidHandle};
    }
    return DispatchIpc(system::syscall_op::kChannelSendPulse, 1U, control_handle_.raw_value(),
                       static_cast<std::uintptr_t>(current_health));
}

Status ServiceRegistrationLease::unregister() noexcept
{
    if (!control_handle_.is_valid())
    {
        lease_id_ = ServiceLeaseId{};
        return Status::ok();
    }
    const Status closeSt = control_handle_.reset();
    lease_id_ = ServiceLeaseId{};
    return closeSt;
}

Expected<ServiceAvailabilityEvent> ServiceAvailabilityWatcher::try_next_event() const noexcept
{
    if (!is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    ServiceAvailabilityEvent ev{};
    const Status st =
        DispatchIpc(system::syscall_op::kChannelReceive, 0x30U, stream_.handle().raw_value(),
                    reinterpret_cast<std::uintptr_t>(&ev));
    return st.is_ok() ? Expected<ServiceAvailabilityEvent>{ev} : unexpected(st);
}

Expected<ServiceDirectory> ServiceDirectory::connect(Deadline deadline) noexcept
{
    const std::uint64_t ns = DeadlineNs(deadline);
    std::uintptr_t raw = 0U;
    const Status st = DispatchIpc(system::syscall_op::kBootstrapEndpointLookup, 0U, Lo32(ns),
                                  Hi32(ns), 0U, 0U, 0U, 0U, &raw);
    if (!st.is_ok())
    {
        return unexpected(st);
    }
    if (raw == kInvalidRawHandle)
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    return ServiceDirectory{DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(raw))};
}

Expected<ServiceRegistrationLease>
ServiceDirectory::register_service(const ServiceRegistrationConfig& config,
                                   system::BorrowedHandle server_endpoint) const noexcept
{
    if (!is_connected() || !server_endpoint.is_valid())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    if (const Status cfgSt = config.validate(); !cfgSt.is_ok())
    {
        return unexpected(cfgSt);
    }
    std::uintptr_t leaseId = 0U;
    std::uintptr_t ctrlRaw = 0U;
    const Status st =
        DispatchIpc(system::syscall_op::kBootstrapEndpointBind, 0U, directory_handle_.raw_value(),
                    reinterpret_cast<std::uintptr_t>(&config), server_endpoint.raw_value(), 0U, 0U,
                    0U, &leaseId, &ctrlRaw);
    if (!st.is_ok())
    {
        return unexpected(st);
    }
    return ServiceRegistrationLease{
        ServiceLeaseId{static_cast<std::uint64_t>(leaseId)},
        DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(ctrlRaw)), config.service_name()};
}

Expected<DescriptorHandle> ServiceDirectory::connect_service(std::string_view service_name,
                                                             ServiceVersion min_version,
                                                             Deadline deadline) const noexcept
{
    if (!is_connected())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    if (service_name.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    const std::uint32_t ver = (static_cast<std::uint32_t>(min_version.major) << 16U) |
                              static_cast<std::uint32_t>(min_version.minor);
    const std::uint64_t ns = DeadlineNs(deadline);
    std::uintptr_t raw = 0U;
    const Status st =
        DispatchIpc(system::syscall_op::kEndpointConnect, 0U, directory_handle_.raw_value(),
                    reinterpret_cast<std::uintptr_t>(service_name.data()), service_name.size(), ver,
                    Lo32(ns), Hi32(ns), &raw);
    if (!st.is_ok())
    {
        return unexpected(st);
    }
    return DescriptorHandle::adopt_raw(static_cast<RawHandleValue>(raw));
}

Expected<ServiceDirectoryRecord>
ServiceDirectory::lookup_service(std::string_view service_name) const noexcept
{
    if (!is_connected())
    {
        return unexpected(Status{StatusCode::InvalidHandle});
    }
    if (service_name.empty())
    {
        return unexpected(Status{StatusCode::InvalidArgument});
    }
    ServiceDirectoryRecord rec{};
    const Status st =
        DispatchIpc(system::syscall_op::kBootstrapEndpointLookup, 1U, directory_handle_.raw_value(),
                    reinterpret_cast<std::uintptr_t>(service_name.data()), service_name.size(),
                    reinterpret_cast<std::uintptr_t>(&rec));
    return st.is_ok() ? Expected<ServiceDirectoryRecord>{rec} : unexpected(st);
}

} // namespace gbx::api::ipc
