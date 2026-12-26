/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Status.hpp
 *
 * Domain-encoded 32-bit status codes and `Status` value type binary-compatible with
 * `GbxStatus` in `Kernel/Abi/Core/Status.h` (`0` = Ok, `< 0` = `-(domain << 16 | code)`).
 * Zero heap, pure constexpr, thread- and ISR-safe.
 */

#pragma once

#include <cstdint>
#include <string_view>

namespace gbx::foundation
{

/// @brief Error domain identifiers occupying bits [30:16] of negative status magnitudes.
/// Domains >= `UserDefinedBase` (0x1000) are reserved for higher-level Api libraries.
enum class ErrorDomain : std::uint16_t
{
    Core = 0x0000,
    Handle = 0x0001,
    MemoryManagement = 0x0002,
    ProcessManagement = 0x0003,
    Messaging = 0x0004,
    VirtualFileSystem = 0x0005,
    BinaryLoader = 0x0006,
    Hardware = 0x0007,
    Security = 0x0008,
    InputOutput = 0x0009,
    NetworkTransport = 0x000A,
    Serialization = 0x000B,
    ExternalService = 0x000C,
    UserDefinedBase = 0x1000,
};

[[nodiscard]] constexpr std::int32_t make_status_code(ErrorDomain domain,
                                                      std::uint16_t code) noexcept
{
    return -static_cast<std::int32_t>((static_cast<std::uint32_t>(domain) << 16U) | code);
}

[[nodiscard]] constexpr std::int32_t make_custom_status_code(std::uint16_t custom_domain_id,
                                                             std::uint16_t code) noexcept
{
    return -static_cast<std::int32_t>((static_cast<std::uint32_t>(custom_domain_id) << 16U) | code);
}

enum class StatusCode : std::int32_t
{
    Ok = 0,

    // Core
    InvalidArgument = make_status_code(ErrorDomain::Core, 1),
    NotSupported = make_status_code(ErrorDomain::Core, 2),
    InternalError = make_status_code(ErrorDomain::Core, 3),
    TimedOut = make_status_code(ErrorDomain::Core, 4),
    Canceled = make_status_code(ErrorDomain::Core, 5),
    WouldBlock = make_status_code(ErrorDomain::Core, 6),
    Busy = make_status_code(ErrorDomain::Core, 7),
    OutOfRange = make_status_code(ErrorDomain::Core, 8),
    BufferTooSmall = make_status_code(ErrorDomain::Core, 9),
    InvalidState = make_status_code(ErrorDomain::Core, 10),
    AbiVersionMismatch = make_status_code(ErrorDomain::Core, 11),
    Interrupted = make_status_code(ErrorDomain::Core, 12),

    // Handles & Capabilities
    InvalidHandle = make_status_code(ErrorDomain::Handle, 1),
    StaleHandle = make_status_code(ErrorDomain::Handle, 2),
    WrongObjectType = make_status_code(ErrorDomain::Handle, 3),
    AccessDenied = make_status_code(ErrorDomain::Handle, 4),
    InsufficientRights = make_status_code(ErrorDomain::Handle, 5),
    CapabilityMissing = make_status_code(ErrorDomain::Handle, 6),
    CapabilityScopeViolation = make_status_code(ErrorDomain::Handle, 7),
    HandleTableExhausted = make_status_code(ErrorDomain::Handle, 8),

    // MemoryManagement
    OutOfMemory = make_status_code(ErrorDomain::MemoryManagement, 1),
    QuotaExceeded = make_status_code(ErrorDomain::MemoryManagement, 2),
    InvalidAlignment = make_status_code(ErrorDomain::MemoryManagement, 3),
    AddressSpaceExhausted = make_status_code(ErrorDomain::MemoryManagement, 4),
    RegionOverlap = make_status_code(ErrorDomain::MemoryManagement, 5),
    MemoryObjectSealed = make_status_code(ErrorDomain::MemoryManagement, 6),
    MemoryObjectPinned = make_status_code(ErrorDomain::MemoryManagement, 7),
    DoubleFree = make_status_code(ErrorDomain::MemoryManagement, 8),
    SlabCorruption = make_status_code(ErrorDomain::MemoryManagement, 9),
    WriteXorExecuteViolation = make_status_code(ErrorDomain::MemoryManagement, 10),
    DmaPinLimitExceeded = make_status_code(ErrorDomain::MemoryManagement, 11),
    CopyOnWriteFault = make_status_code(ErrorDomain::MemoryManagement, 12),
    InvalidVirtualAddress = make_status_code(ErrorDomain::MemoryManagement, 13),
    PagerFaultFailed = make_status_code(ErrorDomain::MemoryManagement, 14),

    // ProcessManagement & BinaryLoader
    InvalidPackageMagic = make_status_code(ErrorDomain::BinaryLoader, 1),
    InvalidElfHeader = make_status_code(ErrorDomain::BinaryLoader, 2),
    UnsupportedRelocation = make_status_code(ErrorDomain::BinaryLoader, 3),
    ChecksumMismatch = make_status_code(ErrorDomain::BinaryLoader, 4),
    PackageHashMismatch = make_status_code(ErrorDomain::BinaryLoader, 5),
    SignatureVerificationFailed = make_status_code(ErrorDomain::BinaryLoader, 6),
    SymbolNotFound = make_status_code(ErrorDomain::BinaryLoader, 7),
    ProcessFaulted = make_status_code(ErrorDomain::ProcessManagement, 1),
    ProcessSuspended = make_status_code(ErrorDomain::ProcessManagement, 2),
    CheckpointCorrupt = make_status_code(ErrorDomain::ProcessManagement, 3),
    DeadlockDetected = make_status_code(ErrorDomain::ProcessManagement, 4),
    InheritanceDepthExceeded = make_status_code(ErrorDomain::ProcessManagement, 5),
    CheckpointUnsupported = make_status_code(ErrorDomain::ProcessManagement, 6),
    CheckpointVersionMismatch = make_status_code(ErrorDomain::ProcessManagement, 7),
    WatchdogExpired = make_status_code(ErrorDomain::ProcessManagement, 8),

    // Messaging
    PeerClosed = make_status_code(ErrorDomain::Messaging, 1),
    QueueFull = make_status_code(ErrorDomain::Messaging, 2),
    QueueEmpty = make_status_code(ErrorDomain::Messaging, 3),
    MessageTooLarge = make_status_code(ErrorDomain::Messaging, 4),
    TooManyHandles = make_status_code(ErrorDomain::Messaging, 5),
    EndpointNotFound = make_status_code(ErrorDomain::Messaging, 6),
    EndpointAlreadyBound = make_status_code(ErrorDomain::Messaging, 7),

    // VirtualFileSystem
    NotFound = make_status_code(ErrorDomain::VirtualFileSystem, 1),
    AlreadyExists = make_status_code(ErrorDomain::VirtualFileSystem, 2),
    IsDirectory = make_status_code(ErrorDomain::VirtualFileSystem, 3),
    NotDirectory = make_status_code(ErrorDomain::VirtualFileSystem, 4),
    DirectoryNotEmpty = make_status_code(ErrorDomain::VirtualFileSystem, 5),
    ReadOnlyFileSystem = make_status_code(ErrorDomain::VirtualFileSystem, 6),
    InputOutputError = make_status_code(ErrorDomain::VirtualFileSystem, 7),
    NoSpaceLeft = make_status_code(ErrorDomain::VirtualFileSystem, 8),
    PathTooLong = make_status_code(ErrorDomain::VirtualFileSystem, 9),
    CrossMountRename = make_status_code(ErrorDomain::VirtualFileSystem, 10),
    MediaRemoved = make_status_code(ErrorDomain::VirtualFileSystem, 11),
    SymbolicLinkLoop = make_status_code(ErrorDomain::VirtualFileSystem, 12),

    // Hardware & Transport
    DeviceOffline = make_status_code(ErrorDomain::Hardware, 1),
    DeviceBusy = make_status_code(ErrorDomain::Hardware, 2),
    HardwareFault = make_status_code(ErrorDomain::Hardware, 3),
    RateLimitExceeded = make_status_code(ErrorDomain::Hardware, 4),
    ProtocolError = make_status_code(ErrorDomain::NetworkTransport, 1),
    ConnectionRefused = make_status_code(ErrorDomain::NetworkTransport, 2),
    ConnectionReset = make_status_code(ErrorDomain::NetworkTransport, 3),
    HostUnreachable = make_status_code(ErrorDomain::NetworkTransport, 4),

    // Security & Serialization
    AuthenticationFailed = make_status_code(ErrorDomain::Security, 1),
    IntegrityCheckFailed = make_status_code(ErrorDomain::Security, 2),
    KeyNotFound = make_status_code(ErrorDomain::Security, 3),
    CryptographicError = make_status_code(ErrorDomain::Security, 4),
    MalformedPayload = make_status_code(ErrorDomain::Serialization, 1),
    SchemaVersionMismatch = make_status_code(ErrorDomain::Serialization, 2),
};

/// @brief Strongly-typed wrapper over `StatusCode` with domain, retry, and permission queries.
class Status
{
public:
    constexpr Status() noexcept = default;
    constexpr Status(StatusCode code) noexcept
        : code_(code)
    {
    }
    constexpr explicit Status(std::int32_t raw_value) noexcept
        : code_(static_cast<StatusCode>(raw_value))
    {
    }

    [[nodiscard]] constexpr bool is_ok() const noexcept { return code_ == StatusCode::Ok; }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return is_ok(); }
    [[nodiscard]] constexpr StatusCode code() const noexcept { return code_; }
    [[nodiscard]] constexpr std::int32_t raw() const noexcept
    {
        return static_cast<std::int32_t>(code_);
    }

    [[nodiscard]] constexpr ErrorDomain domain() const noexcept
    {
        if (is_ok())
        {
            return ErrorDomain::Core;
        }
        const auto magnitude = static_cast<std::uint32_t>(-raw());
        return static_cast<ErrorDomain>((magnitude >> 16U) & 0xFFFFU);
    }

    [[nodiscard]] constexpr std::uint16_t specific_code() const noexcept
    {
        if (is_ok())
        {
            return 0U;
        }
        const auto magnitude = static_cast<std::uint32_t>(-raw());
        return static_cast<std::uint16_t>(magnitude & 0xFFFFU);
    }

    [[nodiscard]] constexpr bool is_retryable() const noexcept
    {
        return code_ == StatusCode::WouldBlock || code_ == StatusCode::Busy ||
               code_ == StatusCode::TimedOut || code_ == StatusCode::QueueFull ||
               code_ == StatusCode::DeviceBusy || code_ == StatusCode::Interrupted;
    }

    [[nodiscard]] constexpr bool is_permission_error() const noexcept
    {
        return code_ == StatusCode::AccessDenied || code_ == StatusCode::InsufficientRights ||
               code_ == StatusCode::CapabilityMissing ||
               code_ == StatusCode::CapabilityScopeViolation;
    }

    [[nodiscard]] constexpr std::string_view domain_name() const noexcept
    {
        switch (domain())
        {
        case ErrorDomain::Core:
            return "Core";
        case ErrorDomain::Handle:
            return "Handle";
        case ErrorDomain::MemoryManagement:
            return "MemoryManagement";
        case ErrorDomain::ProcessManagement:
            return "ProcessManagement";
        case ErrorDomain::Messaging:
            return "Messaging";
        case ErrorDomain::VirtualFileSystem:
            return "VirtualFileSystem";
        case ErrorDomain::BinaryLoader:
            return "BinaryLoader";
        case ErrorDomain::Hardware:
            return "Hardware";
        case ErrorDomain::Security:
            return "Security";
        case ErrorDomain::InputOutput:
            return "InputOutput";
        case ErrorDomain::NetworkTransport:
            return "NetworkTransport";
        case ErrorDomain::Serialization:
            return "Serialization";
        case ErrorDomain::ExternalService:
            return "ExternalService";
        case ErrorDomain::UserDefinedBase:
            return "UserDefined";
        }
        if (static_cast<std::uint16_t>(domain()) >=
            static_cast<std::uint16_t>(ErrorDomain::UserDefinedBase))
        {
            return "UserDefined";
        }
        return "Unknown";
    }

    [[nodiscard]] constexpr bool operator==(const Status&) const noexcept = default;
    [[nodiscard]] static constexpr Status ok() noexcept { return Status{StatusCode::Ok}; }

private:
    StatusCode code_{StatusCode::Ok};
};

} // namespace gbx::foundation
