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

// Kernel-verified caller identity evaluated at IPC and VFS boundaries.
struct CallerIdentity
{
    GbxProcessId processId{0U};
    GbxSecurityDomainId securityDomainId{GBX_SECURITY_DOMAIN_DEFAULT};
    GbxCapabilityProfile capabilities{};
};

// Evaluates capability masks, segment-boundary scope rules, and numeric security domains.
class CapabilityScopeMatcher
{
public:
    [[nodiscard]] static bool HasCapabilities(const GbxCapabilityProfile& profile,
                                              GbxCapabilityMask requiredMask) noexcept;

    [[nodiscard]] static bool IsValidRule(const GbxCapabilityRule& rule) noexcept;

    [[nodiscard]] static bool MatchesBoundaryPrefix(std::string_view pattern,
                                                    std::string_view resource,
                                                    char separator) noexcept;

    [[nodiscard]] static bool MatchesRule(const GbxCapabilityRule& rule,
                                          GbxCapabilityScopeKind kind, std::string_view resource,
                                          std::uint8_t requiredAccess) noexcept;

    [[nodiscard]] static foundation::Status CheckAccess(const CallerIdentity& caller,
                                                        GbxCapabilityMask requiredMask,
                                                        GbxCapabilityScopeKind scopeKind,
                                                        std::string_view resource,
                                                        std::uint8_t requiredAccess) noexcept;

    [[nodiscard]] static foundation::Status CheckDomainIsolation(GbxSecurityDomainId ownerDomain,
                                                                 GbxSecurityDomainId callerDomain,
                                                                 bool isolateDomains) noexcept;

    [[nodiscard]] static foundation::Status
    CheckScopedDomainAccess(const CallerIdentity& caller, GbxSecurityDomainId ownerDomain,
                            bool isolateDomains, GbxCapabilityMask requiredMask,
                            GbxCapabilityScopeKind scopeKind, std::string_view resource,
                            std::uint8_t requiredAccess) noexcept;

private:
    [[nodiscard]] static char SeparatorForKind(GbxCapabilityScopeKind kind) noexcept;
};

} // namespace gbx::kernel::messaging
