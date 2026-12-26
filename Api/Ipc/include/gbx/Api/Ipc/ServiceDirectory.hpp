/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiIpc
 * File:   ServiceDirectory.hpp
 *
 * Layer 2 inter-process messaging, RPC, pulse, and event-bus API header for service directory.
 * Primary types: ServiceLeaseIdTag, ServiceVersion, ServiceHealthState, ServiceDirectoryRecord.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/MessageHeader.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/Process.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::ipc {

inline constexpr std::size_t kMaxServiceNameBytes = 47U;

struct ServiceLeaseIdTag {};
using ServiceLeaseId = foundation::StrongId<ServiceLeaseIdTag, std::uint64_t>;

// Semantic major.minor contract version for backwards-compatible service negotiation.
struct ServiceVersion {
  std::uint16_t major{1U};
  std::uint16_t minor{0U};

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return major != 0U || minor != 0U;
  }

  // True if this provider version satisfies `minimum_required` within the same major ABI epoch.
  [[nodiscard]] constexpr bool satisfies(ServiceVersion minimum_required) const noexcept {
    return is_valid() && (major == minimum_required.major) && (minor >= minimum_required.minor);
  }

  [[nodiscard]] constexpr auto operator<=>(const ServiceVersion&) const noexcept = default;
};

enum class ServiceHealthState : std::uint8_t {
  Starting = 0,
  Healthy = 1,
  Degraded = 2,
  Draining = 3,
  Unresponsive = 4,
  Offline = 5,
};

struct ServiceDirectoryRecord {
  foundation::StaticString<kMaxServiceNameBytes> service_name{};
  ProtocolId protocol_id{};
  ServiceVersion version{1U, 0U};
  system::ProcessId provider_process_id{};
  system::SecurityDomainId security_domain{system::SecurityDomainId::system_domain()};
  ServiceHealthState health_state{ServiceHealthState::Offline};
  foundation::MonotonicTime last_heartbeat{};
};

struct ServiceAvailabilityEvent {
  foundation::StaticString<kMaxServiceNameBytes> service_name{};
  ProtocolId protocol_id{};
  ServiceVersion version{1U, 0U};
  ServiceHealthState health_state{ServiceHealthState::Offline};
  system::ProcessId provider_process_id{};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] constexpr bool is_connectable() const noexcept {
    return health_state == ServiceHealthState::Healthy ||
           health_state == ServiceHealthState::Degraded;
  }
};

// Fluent builder configuring a service advertisement in the `ServiceDirectory`.
class ServiceRegistrationConfig {
 public:
  ServiceRegistrationConfig() noexcept = default;

  explicit ServiceRegistrationConfig(std::string_view canonical_service_name,
                                     ProtocolId contract_protocol = {},
                                     ServiceVersion contract_version = {1U, 0U}) noexcept
      : protocol_id_(contract_protocol.is_valid()
                         ? contract_protocol
                         : protocol_id_from_name(canonical_service_name)),
        version_(contract_version) {
    name_valid_ = service_name_.assign(canonical_service_name);
  }

  ServiceRegistrationConfig& set_service_name(std::string_view canonical_service_name) noexcept {
    name_valid_ = service_name_.assign(canonical_service_name);
    if (!protocol_id_.is_valid() && name_valid_) {
      protocol_id_ = protocol_id_from_name(canonical_service_name);
    }
    return *this;
  }

  ServiceRegistrationConfig& set_protocol_id(ProtocolId contract_protocol) noexcept {
    protocol_id_ = contract_protocol;
    return *this;
  }

  ServiceRegistrationConfig& set_version(ServiceVersion contract_version) noexcept {
    version_ = contract_version;
    return *this;
  }

  ServiceRegistrationConfig& set_heartbeat_timeout(foundation::Duration timeout) noexcept {
    heartbeat_timeout_ = timeout;
    return *this;
  }

  ServiceRegistrationConfig& require_client_capabilities(
      system::ProcessCapabilityMask capabilities) noexcept {
    required_client_capabilities_ = capabilities;
    return *this;
  }

  ServiceRegistrationConfig& set_allow_cross_domain_clients(bool allowed) noexcept {
    allow_cross_domain_ = allowed;
    return *this;
  }

  [[nodiscard]] std::string_view service_name() const noexcept { return service_name_.view(); }
  [[nodiscard]] ProtocolId protocol_id() const noexcept { return protocol_id_; }
  [[nodiscard]] ServiceVersion version() const noexcept { return version_; }
  [[nodiscard]] foundation::Duration heartbeat_timeout() const noexcept {
    return heartbeat_timeout_;
  }
  [[nodiscard]] system::ProcessCapabilityMask required_client_capabilities() const noexcept {
    return required_client_capabilities_;
  }
  [[nodiscard]] bool allow_cross_domain_clients() const noexcept { return allow_cross_domain_; }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!name_valid_ || service_name_.empty() || !protocol_id_.is_valid() || !version_.is_valid()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (heartbeat_timeout_.nanoseconds() <= 0) {
      return foundation::StatusCode::InvalidArgument;
    }
    return foundation::Status::ok();
  }

 private:
  foundation::StaticString<kMaxServiceNameBytes> service_name_{};
  bool name_valid_{false};
  ProtocolId protocol_id_{};
  ServiceVersion version_{1U, 0U};
  foundation::Duration heartbeat_timeout_{foundation::Duration::from_seconds(10)};
  system::ProcessCapabilityMask required_client_capabilities_{};
  bool allow_cross_domain_{false};
};

// Move-only RAII registration lease held by a running service provider.
// Unregisters the endpoint automatically on destruction and reports liveness heartbeats.
class ServiceRegistrationLease {
 public:
  ServiceRegistrationLease() noexcept = default;

  ServiceRegistrationLease(ServiceLeaseId lease_id, system::DescriptorHandle lease_control_handle,
                           std::string_view registered_name) noexcept
      : lease_id_(lease_id), control_handle_(std::move(lease_control_handle)) {
    (void)service_name_.assign(registered_name);
  }

  ServiceRegistrationLease(const ServiceRegistrationLease&) = delete;
  ServiceRegistrationLease& operator=(const ServiceRegistrationLease&) = delete;

  ServiceRegistrationLease(ServiceRegistrationLease&& other) noexcept
      : lease_id_(std::exchange(other.lease_id_, ServiceLeaseId::invalid())),
        control_handle_(std::move(other.control_handle_)),
        service_name_(other.service_name_) {
    other.service_name_.clear();
  }

  ServiceRegistrationLease& operator=(ServiceRegistrationLease&& other) noexcept {
    if (this != &other) {
      (void)unregister();
      lease_id_ = std::exchange(other.lease_id_, ServiceLeaseId::invalid());
      control_handle_ = std::move(other.control_handle_);
      service_name_ = other.service_name_;
      other.service_name_.clear();
    }
    return *this;
  }

  ~ServiceRegistrationLease() noexcept { (void)unregister(); }

  [[nodiscard]] bool is_active() const noexcept {
    return lease_id_.is_valid() && control_handle_.is_valid();
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_active(); }

  [[nodiscard]] ServiceLeaseId lease_id() const noexcept { return lease_id_; }
  [[nodiscard]] std::string_view service_name() const noexcept { return service_name_.view(); }

  // Reports liveness and current health state to prevent watchdog eviction by `ServiceDirectory`.
  [[nodiscard]] foundation::Status report_heartbeat(
      ServiceHealthState current_health = ServiceHealthState::Healthy) const noexcept;

  foundation::Status unregister() noexcept;

 private:
  ServiceLeaseId lease_id_{};
  system::DescriptorHandle control_handle_{};
  foundation::StaticString<kMaxServiceNameBytes> service_name_{};
};

// Move-only RAII watch stream emitting `ServiceAvailabilityEvent` transitions as services
// start, become healthy, degrade, or terminate.
class ServiceAvailabilityWatcher {
 public:
  ServiceAvailabilityWatcher() noexcept = default;
  explicit ServiceAvailabilityWatcher(Channel event_stream) noexcept
      : stream_(std::move(event_stream)) {}

  ServiceAvailabilityWatcher(const ServiceAvailabilityWatcher&) = delete;
  ServiceAvailabilityWatcher& operator=(const ServiceAvailabilityWatcher&) = delete;
  ServiceAvailabilityWatcher(ServiceAvailabilityWatcher&&) noexcept = default;
  ServiceAvailabilityWatcher& operator=(ServiceAvailabilityWatcher&&) noexcept = default;
  ~ServiceAvailabilityWatcher() noexcept = default;

  [[nodiscard]] bool is_valid() const noexcept { return stream_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return stream_.handle(); }

  [[nodiscard]] foundation::Expected<ServiceAvailabilityEvent> try_next_event() const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<ServiceAvailabilityEvent>> async_next_event(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

 private:
  Channel stream_{};
};

// User-space service discovery, capability-brokered connection lookup, and liveness client.
class ServiceDirectory {
 public:
  ServiceDirectory() noexcept = default;
  explicit ServiceDirectory(system::DescriptorHandle directory_endpoint) noexcept
      : directory_handle_(std::move(directory_endpoint)) {}

  ServiceDirectory(const ServiceDirectory&) = delete;
  ServiceDirectory& operator=(const ServiceDirectory&) = delete;
  ServiceDirectory(ServiceDirectory&&) noexcept = default;
  ServiceDirectory& operator=(ServiceDirectory&&) noexcept = default;
  ~ServiceDirectory() noexcept = default;

  [[nodiscard]] static foundation::Expected<ServiceDirectory> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static ServiceDirectory adopt(system::DescriptorHandle directory_endpoint) noexcept {
    return ServiceDirectory{std::move(directory_endpoint)};
  }

  [[nodiscard]] bool is_connected() const noexcept { return directory_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept {
    return directory_handle_.borrow();
  }

  // Publishes `server_endpoint` under `config.service_name()` and returns an RAII heartbeat lease.
  [[nodiscard]] foundation::Expected<ServiceRegistrationLease> register_service(
      const ServiceRegistrationConfig& config,
      system::BorrowedHandle server_endpoint) const noexcept;

  // Resolves `service_name`, verifies `provider_version.satisfies(min_version)`, waits up to
  // `deadline` if the daemon is still starting, and returns an attenuated client endpoint handle.
  [[nodiscard]] foundation::Expected<system::DescriptorHandle> connect_service(
      std::string_view service_name,
      ServiceVersion min_version = ServiceVersion{1U, 0U},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // C++20 coroutine service lookup awaiting service readiness without blocking the EventLoop thread.
  [[nodiscard]] coroutines::Task<foundation::Expected<system::DescriptorHandle>>
  async_connect_service(
      std::string_view service_name,
      ServiceVersion min_version = ServiceVersion{1U, 0U},
      foundation::Deadline deadline = foundation::Deadline::infinite(),
      coroutines::IAsyncExecutor* executor = nullptr) const noexcept;

  [[nodiscard]] foundation::Expected<ServiceDirectoryRecord> lookup_service(
      std::string_view service_name) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> enumerate_services(
      std::span<ServiceDirectoryRecord> out_records) const noexcept;

  [[nodiscard]] foundation::Expected<ServiceAvailabilityWatcher> watch_service_availability(
      std::string_view service_name_prefix = "") const noexcept;

 private:
  system::DescriptorHandle directory_handle_{};
};

static_assert((ServiceVersion{2U, 3U}).satisfies(ServiceVersion{2U, 1U}));
static_assert(!(ServiceVersion{2U, 0U}).satisfies(ServiceVersion{2U, 1U}));
static_assert(!(ServiceVersion{3U, 0U}).satisfies(ServiceVersion{2U, 0U}));

}  // namespace gbx::api::ipc
