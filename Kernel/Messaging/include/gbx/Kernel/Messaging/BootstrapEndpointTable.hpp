/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Messaging)
 * Module: GbxKernelMessaging
 * File:   BootstrapEndpointTable.hpp
 *
 * World0 bootstrap endpoint directory mapping opaque UTF-8 names to IPC
 * KernelObject references. Enforces security-domain isolation and caller
 * capability masks over a fixed static array protected by SpinLock.
 */

#pragma once

#include <array>
#include <cstddef>
#include <string_view>
#include <utility>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/ReferenceCounted.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"
#include "gbx/Kernel/ProcessManagement/KernelObject.hpp"

namespace gbx::kernel::messaging {

/// Pure World0 Kernel bootstrap endpoint directory.
/// Maps opaque UTF-8 endpoint identifiers to SynchronousEndpoint or AsyncChannelObject references
/// gated on GBX_CAP_IPC_ENDPOINT_BIND / GBX_CAP_IPC_ENDPOINT_CONNECT.
/// Knows zero OS service schemas, protocols, or lifecycles.
class BootstrapEndpointTable {
 public:
  static constexpr std::size_t kMaxEndpoints = 48;

  constexpr BootstrapEndpointTable() noexcept = default;
  BootstrapEndpointTable(const BootstrapEndpointTable&) = delete;
  BootstrapEndpointTable& operator=(const BootstrapEndpointTable&) = delete;

  [[nodiscard]] foundation::Status bind_endpoint(
      std::string_view endpoint_name, foundation::ReferencePointer<process::KernelObject> endpoint,
      GbxProcessId owner_process_id, GbxSecurityDomainId security_domain_id,
      GbxCapabilityMask required_caller_capabilities = GBX_CAP_NONE) noexcept {
    if (endpoint_name.empty() || endpoint_name.size() > 47U || !endpoint) {
      return foundation::StatusCode::InvalidArgument;
    }

    foundation::ScopedLock guard(lock_);
    for (const auto& entry : entries_) {
      if (entry.occupied && entry.name.view() == endpoint_name) {
        return foundation::StatusCode::EndpointAlreadyBound;
      }
    }

    for (auto& slot : entries_) {
      if (!slot.occupied) {
        slot.occupied = true;
        slot.name.assign(endpoint_name);
        slot.endpoint = std::move(endpoint);
        slot.owner_process_id = owner_process_id;
        slot.security_domain_id = security_domain_id;
        slot.required_capabilities = required_caller_capabilities;
        ++active_count_;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::QuotaExceeded;
  }

  [[nodiscard]] foundation::Expected<foundation::ReferencePointer<process::KernelObject>>
  lookup_endpoint(std::string_view endpoint_name, GbxSecurityDomainId caller_domain_id,
                  GbxCapabilityMask caller_capabilities) const noexcept {
    if (endpoint_name.empty()) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    foundation::ScopedLock guard(lock_);
    for (const auto& entry : entries_) {
      if (!entry.occupied || entry.name.view() != endpoint_name) {
        continue;
      }
      if (entry.security_domain_id != GBX_SECURITY_DOMAIN_SYSTEM &&
          caller_domain_id != GBX_SECURITY_DOMAIN_SYSTEM &&
          entry.security_domain_id != caller_domain_id) {
        return foundation::Status{foundation::StatusCode::AccessDenied};
      }
      if ((caller_capabilities & entry.required_capabilities) != entry.required_capabilities) {
        return foundation::Status{foundation::StatusCode::CapabilityMissing};
      }
      return entry.endpoint;
    }
    return foundation::Status{foundation::StatusCode::EndpointNotFound};
  }

  [[nodiscard]] foundation::Status unbind_endpoint(std::string_view endpoint_name,
                                                   GbxProcessId caller_process_id,
                                                   bool privileged_override = false) noexcept {
    foundation::ScopedLock guard(lock_);
    for (auto& entry : entries_) {
      if (entry.occupied && entry.name.view() == endpoint_name) {
        if (!privileged_override && entry.owner_process_id != caller_process_id) {
          return foundation::StatusCode::AccessDenied;
        }
        entry.endpoint.reset();
        entry.name.clear();
        entry.occupied = false;
        if (active_count_ > 0) {
          --active_count_;
        }
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::EndpointNotFound;
  }

  std::size_t unbind_all_for_process(GbxProcessId exiting_process_id) noexcept {
    foundation::ScopedLock guard(lock_);
    std::size_t removed = 0;
    for (auto& entry : entries_) {
      if (entry.occupied && entry.owner_process_id == exiting_process_id) {
        entry.endpoint.reset();
        entry.name.clear();
        entry.occupied = false;
        ++removed;
        if (active_count_ > 0) {
          --active_count_;
        }
      }
    }
    return removed;
  }

  [[nodiscard]] std::size_t active_count() const noexcept {
    foundation::ScopedLock guard(lock_);
    return active_count_;
  }

 private:
  struct Entry {
    bool occupied{false};
    foundation::StaticString<47> name{};
    foundation::ReferencePointer<process::KernelObject> endpoint{};
    GbxProcessId owner_process_id{0};
    GbxSecurityDomainId security_domain_id{GBX_SECURITY_DOMAIN_SYSTEM};
    GbxCapabilityMask required_capabilities{GBX_CAP_NONE};
  };

  mutable foundation::SpinLock lock_{};
  std::array<Entry, kMaxEndpoints> entries_{};
  std::size_t active_count_{0};
};

}  // namespace gbx::kernel::messaging
