/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Messaging)
 * Module: GbxKernelMessaging
 * File:   CapabilityScopeMatcher.hpp
 *
 * Declares CapabilityScopeMatcher, evaluating capability bitmasks,
 * segment-boundary scope prefixes, and numeric security-domain isolation at
 * IPC and VFS boundaries. Stateless and zero-allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Core/Capabilities.h"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/Abi/Core/SecurityIdentity.h"

namespace gbx::kernel::messaging
{

/// Kernel-verified caller identity evaluated at IPC and VFS boundaries.
struct CallerIdentity
{
    GbxProcessId processId{0U}; ///< Verified caller process ID.
    GbxSecurityDomainId securityDomainId{GBX_SECURITY_DOMAIN_DEFAULT}; ///< Numeric domain ID.
    GbxCapabilityProfile capabilities{}; ///< Capability mask and scope rules.
};

/// Evaluates capability masks, segment-boundary scope rules, and numeric security domains.
class CapabilityScopeMatcher
{
public:
    /// Returns true if profile.mask contains every bit set in requiredMask.
    [[nodiscard]] static bool HasCapabilities(const GbxCapabilityProfile& profile,
                                              GbxCapabilityMask requiredMask) noexcept;

    /// Checks that rule has a valid scope kind, length, and no NUL/surrounding whitespace.
    [[nodiscard]] static bool IsValidRule(const GbxCapabilityRule& rule) noexcept;

    /// Matches pattern against resource only at separator boundaries (e.g. '/' or '.').
    [[nodiscard]] static bool MatchesBoundaryPrefix(std::string_view pattern,
                                                    std::string_view resource,
                                                    char separator) noexcept;

    /// Returns true if rule grants requiredAccess for kind and resource.
    [[nodiscard]] static bool MatchesRule(const GbxCapabilityRule& rule,
                                          GbxCapabilityScopeKind kind, std::string_view resource,
                                          std::uint8_t requiredAccess) noexcept;

    /// Enforces both capability bitmask and scoped rule matching for caller.
    [[nodiscard]] static foundation::Status CheckAccess(const CallerIdentity& caller,
                                                        GbxCapabilityMask requiredMask,
                                                        GbxCapabilityScopeKind scopeKind,
                                                        std::string_view resource,
                                                        std::uint8_t requiredAccess) noexcept;

    /// Enforces cross-domain isolation unless disabled or either side is SYSTEM domain.
    [[nodiscard]] static foundation::Status CheckDomainIsolation(GbxSecurityDomainId ownerDomain,
                                                                 GbxSecurityDomainId callerDomain,
                                                                 bool isolateDomains) noexcept;

    /// Combines domain isolation and scoped capability checks in a single call.
    [[nodiscard]] static foundation::Status
    CheckScopedDomainAccess(const CallerIdentity& caller, GbxSecurityDomainId ownerDomain,
                            bool isolateDomains, GbxCapabilityMask requiredMask,
                            GbxCapabilityScopeKind scopeKind, std::string_view resource,
                            std::uint8_t requiredAccess) noexcept;

private:
    [[nodiscard]] static char SeparatorForKind(GbxCapabilityScopeKind kind) noexcept;
};

} // namespace gbx::kernel::messaging
