/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Messaging)
 * Module: GbxKernelMessaging
 * File:   CapabilityScopeMatcher.cpp
 *
 * Implements capability bitmask checks, separator-boundary prefix matching,
 * and numeric security-domain isolation using Foundation AsciiText helpers.
 */

#include "gbx/Kernel/Messaging/CapabilityScopeMatcher.hpp"

#include "gbx/Foundation/AsciiText.hpp"

namespace gbx::kernel::messaging
{

char CapabilityScopeMatcher::SeparatorForKind(GbxCapabilityScopeKind kind) noexcept
{
    switch (kind)
    {
    case GBX_SCOPE_VFS_PATH_PREFIX:
    case GBX_SCOPE_DEVICE_NODE:
        return '/';
    case GBX_SCOPE_IPC_ENDPOINT_NAME:
    case GBX_SCOPE_USER_DEFINED:
        return '.';
    case GBX_SCOPE_NONE:
        return '\0';
    }
    return '\0';
}

bool CapabilityScopeMatcher::HasCapabilities(const GbxCapabilityProfile& profile,
                                             GbxCapabilityMask requiredMask) noexcept
{
    return (profile.mask & requiredMask) == requiredMask;
}

bool CapabilityScopeMatcher::IsValidRule(const GbxCapabilityRule& rule) noexcept
{
    if (rule.kind == GBX_SCOPE_NONE || rule.kind > GBX_SCOPE_USER_DEFINED)
    {
        return false;
    }
    if (rule.pattern_length == 0U || rule.pattern_length >= sizeof(rule.pattern))
    {
        return false;
    }
    const std::string_view raw{rule.pattern, rule.pattern_length};
    if (raw.find('\0') != std::string_view::npos)
    {
        return false;
    }
    const std::string_view trimmed = foundation::AsciiText::TrimWhitespace(raw);
    return !trimmed.empty() && trimmed.size() == raw.size();
}

bool CapabilityScopeMatcher::MatchesBoundaryPrefix(std::string_view pattern,
                                                   std::string_view resource,
                                                   char separator) noexcept
{
    if (pattern.empty() || resource.empty() || separator == '\0')
    {
        return false;
    }
    if (separator == '/' && pattern == "/")
    {
        return resource.front() == '/';
    }
    if (!resource.starts_with(pattern))
    {
        return false;
    }
    if (resource.size() == pattern.size())
    {
        return true;
    }
    if (pattern.back() == separator)
    {
        return true;
    }
    return resource[pattern.size()] == separator;
}

bool CapabilityScopeMatcher::MatchesRule(const GbxCapabilityRule& rule, GbxCapabilityScopeKind kind,
                                         std::string_view resource,
                                         std::uint8_t requiredAccess) noexcept
{
    if (!IsValidRule(rule) || rule.kind != kind)
    {
        return false;
    }
    if ((rule.access_flags & requiredAccess) != requiredAccess)
    {
        return false;
    }
    const std::string_view pattern{rule.pattern, rule.pattern_length};
    return MatchesBoundaryPrefix(pattern, resource, SeparatorForKind(kind));
}

foundation::Status CapabilityScopeMatcher::CheckAccess(const CallerIdentity& caller,
                                                       GbxCapabilityMask requiredMask,
                                                       GbxCapabilityScopeKind scopeKind,
                                                       std::string_view resource,
                                                       std::uint8_t requiredAccess) noexcept
{
    if (!HasCapabilities(caller.capabilities, requiredMask))
    {
        return foundation::StatusCode::CapabilityMissing;
    }
    if (scopeKind == GBX_SCOPE_NONE || requiredAccess == 0U)
    {
        return foundation::Status::ok();
    }
    const std::uint32_t ruleLimit = (caller.capabilities.rule_count <= GBX_MAX_CAPABILITY_RULES)
                                        ? caller.capabilities.rule_count
                                        : GBX_MAX_CAPABILITY_RULES;
    for (std::uint32_t i = 0U; i < ruleLimit; ++i)
    {
        if (MatchesRule(caller.capabilities.rules[i], scopeKind, resource, requiredAccess))
        {
            return foundation::Status::ok();
        }
    }
    return foundation::StatusCode::CapabilityScopeViolation;
}

foundation::Status CapabilityScopeMatcher::CheckDomainIsolation(GbxSecurityDomainId ownerDomain,
                                                                GbxSecurityDomainId callerDomain,
                                                                bool isolateDomains) noexcept
{
    if (!isolateDomains)
    {
        return foundation::Status::ok();
    }
    if (ownerDomain == GBX_SECURITY_DOMAIN_SYSTEM || callerDomain == GBX_SECURITY_DOMAIN_SYSTEM)
    {
        return foundation::Status::ok();
    }
    if (ownerDomain != callerDomain)
    {
        return foundation::StatusCode::AccessDenied;
    }
    return foundation::Status::ok();
}

foundation::Status CapabilityScopeMatcher::CheckScopedDomainAccess(
    const CallerIdentity& caller, GbxSecurityDomainId ownerDomain, bool isolateDomains,
    GbxCapabilityMask requiredMask, GbxCapabilityScopeKind scopeKind, std::string_view resource,
    std::uint8_t requiredAccess) noexcept
{
    const foundation::Status domainStatus =
        CheckDomainIsolation(ownerDomain, caller.securityDomainId, isolateDomains);
    if (!domainStatus.is_ok())
    {
        return domainStatus;
    }
    return CheckAccess(caller, requiredMask, scopeKind, resource, requiredAccess);
}

} // namespace gbx::kernel::messaging
