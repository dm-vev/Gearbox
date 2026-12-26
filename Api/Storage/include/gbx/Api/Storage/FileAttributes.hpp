/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   FileAttributes.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for file attributes.
 * Primary types: FileSystemDeviceIdTag, VirtualNodeIdTag, MediaGenerationTag, NodeKind.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <type_traits>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::storage {

struct FileSystemDeviceIdTag {};
using FileSystemDeviceId = foundation::StrongId<FileSystemDeviceIdTag, std::uint32_t>;

struct VirtualNodeIdTag {};
using VirtualNodeId = foundation::StrongId<VirtualNodeIdTag, std::uint64_t>;

// Monotonic media epoch incremented whenever removable storage (microSD) is inserted or ejected.
struct MediaGenerationTag {};
using MediaGeneration = foundation::StrongId<MediaGenerationTag, std::uint32_t>;

enum class NodeKind : std::uint8_t {
  Unknown = 0,
  RegularFile = 1,
  Directory = 2,
  SymbolicLink = 3,
  CharacterDevice = 4,
  BlockDevice = 5,
  Pipe = 6,
  SocketNode = 7,
  SyntheticSystemNode = 8,
  ServiceNode = 9,
};

// Node access permission bits (`std::uint32_t` underlying type prevents C++ integer-promotion
// narrowing inside `foundation::Flags<PermissionBit>`, masked cleanly to 16 bits on the VFS wire).
enum class PermissionBit : std::uint32_t {
  None = 0U,
  WorldExecute = (1U << 0),
  WorldWrite = (1U << 1),
  WorldRead = (1U << 2),
  ServiceExecute = (1U << 3),
  ServiceWrite = (1U << 4),
  ServiceRead = (1U << 5),
  OwnerExecute = (1U << 6),
  OwnerWrite = (1U << 7),
  OwnerRead = (1U << 8),
  Immutable = (1U << 12),
  SystemHidden = (1U << 13),
};

class PermissionMask : public foundation::Flags<PermissionBit> {
 public:
  using Base = foundation::Flags<PermissionBit>;
  using Base::Base;

  constexpr PermissionMask() noexcept = default;
  constexpr PermissionMask(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr PermissionBit None = PermissionBit::None;
  static constexpr PermissionBit WorldExecute = PermissionBit::WorldExecute;
  static constexpr PermissionBit WorldWrite = PermissionBit::WorldWrite;
  static constexpr PermissionBit WorldRead = PermissionBit::WorldRead;
  static constexpr PermissionBit ServiceExecute = PermissionBit::ServiceExecute;
  static constexpr PermissionBit ServiceWrite = PermissionBit::ServiceWrite;
  static constexpr PermissionBit ServiceRead = PermissionBit::ServiceRead;
  static constexpr PermissionBit OwnerExecute = PermissionBit::OwnerExecute;
  static constexpr PermissionBit OwnerWrite = PermissionBit::OwnerWrite;
  static constexpr PermissionBit OwnerRead = PermissionBit::OwnerRead;
  static constexpr PermissionBit Immutable = PermissionBit::Immutable;
  static constexpr PermissionBit SystemHidden = PermissionBit::SystemHidden;

  [[nodiscard]] static constexpr PermissionMask default_file() noexcept {
    return PermissionMask{PermissionBit::OwnerRead} | PermissionMask{PermissionBit::OwnerWrite} |
           PermissionMask{PermissionBit::ServiceRead} | PermissionMask{PermissionBit::WorldRead};
  }

  [[nodiscard]] static constexpr PermissionMask private_owner_file() noexcept {
    return PermissionMask{PermissionBit::OwnerRead} | PermissionMask{PermissionBit::OwnerWrite};
  }

  [[nodiscard]] static constexpr PermissionMask default_directory() noexcept {
    return PermissionMask{PermissionBit::OwnerRead} | PermissionMask{PermissionBit::OwnerWrite} |
           PermissionMask{PermissionBit::OwnerExecute} |
           PermissionMask{PermissionBit::ServiceRead} |
           PermissionMask{PermissionBit::ServiceExecute} |
           PermissionMask{PermissionBit::WorldRead} | PermissionMask{PermissionBit::WorldExecute};
  }

  [[nodiscard]] constexpr std::uint16_t wire_bits16() const noexcept {
    return static_cast<std::uint16_t>(bits() & 0xFFFFU);
  }

  [[nodiscard]] constexpr PermissionMask operator|(PermissionMask rhs) const noexcept {
    return PermissionMask{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr PermissionMask operator&(PermissionMask rhs) const noexcept {
    return PermissionMask{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr PermissionMask operator~() const noexcept {
    return PermissionMask{~static_cast<Base>(*this)};
  }

  constexpr PermissionMask& operator|=(PermissionMask rhs) noexcept {
    static_cast<Base&>(*this) |= static_cast<Base>(rhs);
    return *this;
  }

  constexpr PermissionMask& operator&=(PermissionMask rhs) noexcept {
    static_cast<Base&>(*this) &= static_cast<Base>(rhs);
    return *this;
  }

  [[nodiscard]] constexpr bool operator==(const PermissionMask&) const noexcept = default;
};

[[nodiscard]] constexpr PermissionMask operator|(PermissionBit lhs, PermissionBit rhs) noexcept {
  return PermissionMask{lhs} | PermissionMask{rhs};
}

enum class FileAttributeFlag : std::uint32_t {
  None = 0U,
  ReadOnly = (1U << 0),
  ArchiveDirty = (1U << 1),
  Encrypted = (1U << 2),
  XipEligible = (1U << 3),
  MountRoot = (1U << 4),
};

using FileAttributeFlags = foundation::Flags<FileAttributeFlag>;

[[nodiscard]] constexpr FileAttributeFlags operator|(FileAttributeFlag lhs,
                                                     FileAttributeFlag rhs) noexcept {
  return FileAttributeFlags{lhs} | FileAttributeFlags{rhs};
}

// Comprehensive VFS node metadata snapshot including removable media generation and XIP/encryption
// capability flags.
struct FileAttributes {
  FileSystemDeviceId device_id{};
  VirtualNodeId node_id{};
  NodeKind kind{NodeKind::Unknown};
  FileAttributeFlags attribute_flags{};
  PermissionMask permissions{PermissionMask::default_file()};
  std::uint32_t link_count{1U};
  std::uint32_t preferred_io_block_bytes{4096U};
  MediaGeneration media_generation{};
  std::uint64_t size_bytes{0ULL};
  std::uint64_t allocated_bytes{0ULL};
  system::UtcTimestamp created_utc{};
  system::UtcTimestamp modified_utc{};
  system::UtcTimestamp accessed_utc{};
  system::UtcTimestamp metadata_changed_utc{};
  std::uint64_t node_generation{0ULL};

  [[nodiscard]] constexpr bool is_regular_file() const noexcept {
    return kind == NodeKind::RegularFile;
  }
  [[nodiscard]] constexpr bool is_directory() const noexcept {
    return kind == NodeKind::Directory;
  }
  [[nodiscard]] constexpr bool is_symbolic_link() const noexcept {
    return kind == NodeKind::SymbolicLink;
  }
  [[nodiscard]] constexpr bool is_character_device() const noexcept {
    return kind == NodeKind::CharacterDevice;
  }
  [[nodiscard]] constexpr bool is_block_device() const noexcept {
    return kind == NodeKind::BlockDevice;
  }
  [[nodiscard]] constexpr bool is_pipe() const noexcept {
    return kind == NodeKind::Pipe;
  }
  [[nodiscard]] constexpr bool is_service_node() const noexcept {
    return kind == NodeKind::ServiceNode;
  }

  [[nodiscard]] constexpr bool is_read_only() const noexcept {
    return attribute_flags.has(FileAttributeFlag::ReadOnly) ||
           permissions.has(PermissionBit::Immutable);
  }

  [[nodiscard]] constexpr bool is_encrypted() const noexcept {
    return attribute_flags.has(FileAttributeFlag::Encrypted);
  }

  [[nodiscard]] constexpr bool is_xip_eligible() const noexcept {
    return attribute_flags.has(FileAttributeFlag::XipEligible);
  }

  [[nodiscard]] constexpr bool is_mount_root() const noexcept {
    return attribute_flags.has(FileAttributeFlag::MountRoot);
  }

  [[nodiscard]] constexpr bool operator==(const FileAttributes&) const noexcept = default;
};

// Matches frozen `GbxSetAttributesMask` (`VfsTypes.h:132-140`) bit-for-bit, including `SizeBytes`
// (`ftruncate` over `GBX_RESMGR_OP_SET_ATTR`).
enum class AttributeUpdateField : std::uint32_t {
  None = 0U,
  Permissions = (1U << 0),
  AttributeFlags = (1U << 1),
  SizeBytes = (1U << 2),
  CreatedTime = (1U << 3),
  ModifiedTime = (1U << 4),
  AccessedTime = (1U << 5),
};

using AttributeUpdateMask = foundation::Flags<AttributeUpdateField>;

[[nodiscard]] constexpr AttributeUpdateMask operator|(AttributeUpdateField lhs,
                                                      AttributeUpdateField rhs) noexcept {
  return AttributeUpdateMask{lhs} | AttributeUpdateMask{rhs};
}

// Fluent metadata and size mutation builder for `File::set_attributes` and `ResourceServer::on_set_attributes`.
class AttributeUpdateRequest {
 public:
  constexpr AttributeUpdateRequest() noexcept = default;

  constexpr AttributeUpdateRequest& set_permissions(PermissionMask updated_permissions) noexcept {
    valid_fields_.set(AttributeUpdateField::Permissions);
    permissions_ = updated_permissions;
    return *this;
  }

  constexpr AttributeUpdateRequest& set_attribute_flags(FileAttributeFlags updated_flags) noexcept {
    valid_fields_.set(AttributeUpdateField::AttributeFlags);
    attribute_flags_ = updated_flags;
    return *this;
  }

  constexpr AttributeUpdateRequest& set_size_bytes(std::uint64_t new_size_bytes) noexcept {
    valid_fields_.set(AttributeUpdateField::SizeBytes);
    size_bytes_ = new_size_bytes;
    return *this;
  }

  constexpr AttributeUpdateRequest& set_created_utc(system::UtcTimestamp timestamp) noexcept {
    valid_fields_.set(AttributeUpdateField::CreatedTime);
    created_utc_ = timestamp;
    return *this;
  }

  constexpr AttributeUpdateRequest& set_modified_utc(system::UtcTimestamp timestamp) noexcept {
    valid_fields_.set(AttributeUpdateField::ModifiedTime);
    modified_utc_ = timestamp;
    return *this;
  }

  constexpr AttributeUpdateRequest& set_accessed_utc(system::UtcTimestamp timestamp) noexcept {
    valid_fields_.set(AttributeUpdateField::AccessedTime);
    accessed_utc_ = timestamp;
    return *this;
  }

  [[nodiscard]] constexpr AttributeUpdateMask valid_fields() const noexcept {
    return valid_fields_;
  }
  [[nodiscard]] constexpr bool has_permissions_update() const noexcept {
    return valid_fields_.has(AttributeUpdateField::Permissions);
  }
  [[nodiscard]] constexpr bool has_attribute_flags_update() const noexcept {
    return valid_fields_.has(AttributeUpdateField::AttributeFlags);
  }
  [[nodiscard]] constexpr bool has_size_update() const noexcept {
    return valid_fields_.has(AttributeUpdateField::SizeBytes);
  }
  [[nodiscard]] constexpr PermissionMask permissions() const noexcept { return permissions_; }
  [[nodiscard]] constexpr FileAttributeFlags attribute_flags() const noexcept {
    return attribute_flags_;
  }
  [[nodiscard]] constexpr std::uint64_t size_bytes() const noexcept { return size_bytes_; }
  [[nodiscard]] constexpr system::UtcTimestamp created_utc() const noexcept { return created_utc_; }
  [[nodiscard]] constexpr system::UtcTimestamp modified_utc() const noexcept {
    return modified_utc_;
  }
  [[nodiscard]] constexpr system::UtcTimestamp accessed_utc() const noexcept {
    return accessed_utc_;
  }

 private:
  AttributeUpdateMask valid_fields_{};
  PermissionMask permissions_{};
  FileAttributeFlags attribute_flags_{};
  std::uint64_t size_bytes_{0ULL};
  system::UtcTimestamp created_utc_{};
  system::UtcTimestamp modified_utc_{};
  system::UtcTimestamp accessed_utc_{};
};

static_assert(std::is_trivially_copyable_v<FileAttributes>);
static_assert(PermissionMask::default_file().has(PermissionBit::OwnerRead));
static_assert(PermissionMask::default_file().has(PermissionBit::OwnerWrite));
static_assert(!PermissionMask::private_owner_file().has(PermissionBit::WorldRead));
static_assert(AttributeUpdateRequest{}.set_size_bytes(4096ULL).has_size_update());

}  // namespace gbx::api::storage
