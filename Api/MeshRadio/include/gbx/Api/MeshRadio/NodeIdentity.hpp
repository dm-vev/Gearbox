/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   NodeIdentity.hpp
 *
 * Layer 2 mesh radio protocol, routing, node directory, and packet API header for node identity.
 * Primary types: NodeNumber32Tag, NodeNumber64Tag, KeyTrustState, NodeIdentity.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Format.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::mesh_radio {

struct NodeNumber32Tag {};
using NodeNumber32 = foundation::StrongId<NodeNumber32Tag, std::uint32_t>;

struct NodeNumber64Tag {};
using NodeNumber64 = foundation::StrongId<NodeNumber64Tag, std::uint64_t>;

inline constexpr std::size_t kEd25519PublicKeyBytes = 32U;
inline constexpr std::size_t kX25519PublicKeyBytes = 32U;
inline constexpr std::uint32_t kBroadcastNodeNumber32 = 0xFFFFFFFFU;

enum class KeyTrustState : std::uint8_t {
  UnverifiedNoPublicKey = 0,
  TrustOnFirstUse = 1,
  VerifiedOutOfBand = 2,
  KeyConflictAlert = 3,
  Revoked = 4,
};

// Unified cryptographic & addressing identity spanning both Meshtastic (MAC-derived 32-bit node ID
// + X25519 PKI) and MeshCore (32-byte Ed25519 signing key + optional 32-byte X25519 ECDH key +
// 1-byte repeater path hash).
//
// Invariants:
//   - `operator==` is a strict, transitive equivalence relation over `(node_num_64_, node_num_32_,
//     has_ed25519_key_, ed25519_public_key_, has_x25519_key_, x25519_public_key_)` consistent
//     with `DefaultHasher<NodeIdentity>` (`a == b` always implies `hash(a) == hash(b)`).
//   - Meshtastic 32-bit `NodeNumber32` values are NEVER fabricated from X25519 public key bytes;
//     pair an explicit MAC-derived `NodeNumber32` with X25519 via `from_node_number_with_x25519`
//     or `from_node_number_with_public_keys`.
//   - Observing or attaching a differing public key onto an already-pinned TOFU/verified identity
//     transitions `trust_state_` to `KeyTrustState::KeyConflictAlert` without clobbering the
//     previously pinned key.
class NodeIdentity {
 public:
  constexpr NodeIdentity() noexcept = default;

  [[nodiscard]] static constexpr NodeIdentity from_node_number32(
      std::uint32_t raw_node_num, std::uint64_t mac_48_prefix = 0ULL) noexcept {
    NodeIdentity id{};
    id.node_num_32_ = NodeNumber32{raw_node_num};
    const std::uint64_t upper = (mac_48_prefix & 0xFFFF00000000ULL);
    id.node_num_64_ = NodeNumber64{upper | static_cast<std::uint64_t>(raw_node_num)};
    return id;
  }

  // Pairs an explicit MAC-derived Meshtastic `NodeNumber32` with its 32-byte X25519 PKI key.
  [[nodiscard]] static constexpr foundation::Status try_from_node_number_with_x25519(
      NodeNumber32 node_num,
      std::span<const std::uint8_t> x25519_encryption_pk,
      NodeIdentity& out_identity,
      std::uint64_t mac_48_prefix = 0ULL,
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    return try_from_node_number_with_public_keys(
        node_num, {}, x25519_encryption_pk, out_identity, mac_48_prefix, initial_trust);
  }

  [[nodiscard]] static constexpr foundation::Status try_from_node_number_with_x25519(
      std::uint32_t raw_node_num,
      std::span<const std::uint8_t> x25519_encryption_pk,
      NodeIdentity& out_identity,
      std::uint64_t mac_48_prefix = 0ULL,
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    return try_from_node_number_with_public_keys(
        NodeNumber32{raw_node_num}, {}, x25519_encryption_pk, out_identity, mac_48_prefix,
        initial_trust);
  }

  [[nodiscard]] static foundation::Expected<NodeIdentity> from_node_number_with_x25519(
      NodeNumber32 node_num,
      std::span<const std::uint8_t> x25519_encryption_pk,
      std::uint64_t mac_48_prefix = 0ULL,
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    return from_node_number_with_public_keys(
        node_num, {}, x25519_encryption_pk, mac_48_prefix, initial_trust);
  }

  [[nodiscard]] static foundation::Expected<NodeIdentity> from_node_number_with_x25519(
      std::uint32_t raw_node_num,
      std::span<const std::uint8_t> x25519_encryption_pk,
      std::uint64_t mac_48_prefix = 0ULL,
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    return from_node_number_with_public_keys(
        NodeNumber32{raw_node_num}, {}, x25519_encryption_pk, mac_48_prefix, initial_trust);
  }

  // Pairs an explicit MAC-derived `NodeNumber32` with X25519 and/or Ed25519 public keys.
  [[nodiscard]] static constexpr foundation::Status try_from_node_number_with_public_keys(
      NodeNumber32 node_num,
      std::span<const std::uint8_t> ed25519_signing_pk,
      std::span<const std::uint8_t> x25519_encryption_pk,
      NodeIdentity& out_identity,
      std::uint64_t mac_48_prefix = 0ULL,
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    if (!node_num.is_valid() || node_num.raw() == kBroadcastNodeNumber32) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if ((!ed25519_signing_pk.empty() && ed25519_signing_pk.size() != kEd25519PublicKeyBytes) ||
        (!x25519_encryption_pk.empty() && x25519_encryption_pk.size() != kX25519PublicKeyBytes) ||
        (ed25519_signing_pk.empty() && x25519_encryption_pk.empty())) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    NodeIdentity id = from_node_number32(node_num.raw(), mac_48_prefix);
    if (!ed25519_signing_pk.empty()) {
      for (std::size_t i = 0U; i < kEd25519PublicKeyBytes; ++i) {
        id.ed25519_public_key_[i] = ed25519_signing_pk[i];
      }
      id.has_ed25519_key_ = true;
    }
    if (!x25519_encryption_pk.empty()) {
      for (std::size_t i = 0U; i < kX25519PublicKeyBytes; ++i) {
        id.x25519_public_key_[i] = x25519_encryption_pk[i];
      }
      id.has_x25519_key_ = true;
    }
    id.trust_state_ = initial_trust;
    out_identity = id;
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<NodeIdentity>
  from_node_number_with_public_keys(
      NodeNumber32 node_num,
      std::span<const std::uint8_t> ed25519_signing_pk,
      std::span<const std::uint8_t> x25519_encryption_pk,
      std::uint64_t mac_48_prefix = 0ULL,
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    NodeIdentity id{};
    const foundation::Status st = try_from_node_number_with_public_keys(
        node_num, ed25519_signing_pk, x25519_encryption_pk, id, mac_48_prefix, initial_trust);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return id;
  }

  // Constructs a MeshCore Ed25519-addressed identity (requiring a 32-byte Ed25519 signing key,
  // plus an optional 32-byte X25519 ECDH key). Rejects empty `ed25519_signing_pk` so bogus
  // Meshtastic 32-bit NodeNumbers are never derived from X25519 key bytes.
  [[nodiscard]] static constexpr foundation::Status try_from_ed25519_public_key(
      std::span<const std::uint8_t> ed25519_signing_pk,
      NodeIdentity& out_identity,
      std::span<const std::uint8_t> x25519_encryption_pk = {},
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    if (ed25519_signing_pk.size() != kEd25519PublicKeyBytes ||
        (!x25519_encryption_pk.empty() && x25519_encryption_pk.size() != kX25519PublicKeyBytes)) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    NodeIdentity id{};
    for (std::size_t i = 0U; i < kEd25519PublicKeyBytes; ++i) {
      id.ed25519_public_key_[i] = ed25519_signing_pk[i];
    }
    id.has_ed25519_key_ = true;

    if (!x25519_encryption_pk.empty()) {
      for (std::size_t i = 0U; i < kX25519PublicKeyBytes; ++i) {
        id.x25519_public_key_[i] = x25519_encryption_pk[i];
      }
      id.has_x25519_key_ = true;
    }

    const std::uint64_t prefix64 = foundation::read_big_endian_u64(id.ed25519_public_key_.data());
    auto low32 = static_cast<std::uint32_t>(prefix64 & 0xFFFFFFFFULL);
    if (low32 == 0U || low32 == kBroadcastNodeNumber32) {
      low32 ^= 0x00000001U;
    }
    id.node_num_64_ = NodeNumber64{prefix64 != 0ULL ? prefix64 : 1ULL};
    id.node_num_32_ = NodeNumber32{low32};
    id.trust_state_ = initial_trust;
    out_identity = id;
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<NodeIdentity> from_ed25519_public_key(
      std::span<const std::uint8_t> ed25519_signing_pk,
      std::span<const std::uint8_t> x25519_encryption_pk = {},
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    NodeIdentity id{};
    const foundation::Status st =
        try_from_ed25519_public_key(ed25519_signing_pk, id, x25519_encryption_pk, initial_trust);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return id;
  }

  // MeshCore Ed25519 + optional X25519 factory. Requires `ed25519_signing_pk` (`32` bytes); for
  // Meshtastic X25519-only nodes, use `from_node_number_with_x25519` with the MAC-derived NodeNum.
  [[nodiscard]] static constexpr foundation::Status try_from_public_keys(
      std::span<const std::uint8_t> ed25519_signing_pk,
      std::span<const std::uint8_t> x25519_encryption_pk,
      NodeIdentity& out_identity,
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    return try_from_ed25519_public_key(ed25519_signing_pk, out_identity, x25519_encryption_pk,
                                       initial_trust);
  }

  [[nodiscard]] static foundation::Expected<NodeIdentity> from_public_keys(
      std::span<const std::uint8_t> ed25519_signing_pk,
      std::span<const std::uint8_t> x25519_encryption_pk,
      KeyTrustState initial_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    return from_ed25519_public_key(ed25519_signing_pk, x25519_encryption_pk, initial_trust);
  }

  // Parses canonical short hex IDs such as `"!a1b2c3d4"` or `"A1B2C3D4"`.
  [[nodiscard]] static foundation::Expected<NodeIdentity> parse_short_hex_id(
      std::string_view text) noexcept {
    if (!text.empty() && text.front() == '!') {
      text.remove_prefix(1U);
    }
    if (text.size() != 8U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    std::uint32_t acc = 0U;
    for (char ch : text) {
      std::uint32_t nibble = 0U;
      if (ch >= '0' && ch <= '9') {
        nibble = static_cast<std::uint32_t>(ch - '0');
      } else if (ch >= 'a' && ch <= 'f') {
        nibble = static_cast<std::uint32_t>(10 + (ch - 'a'));
      } else if (ch >= 'A' && ch <= 'F') {
        nibble = static_cast<std::uint32_t>(10 + (ch - 'A'));
      } else {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
      }
      acc = (acc << 4U) | nibble;
    }
    if (acc == 0U || acc == kBroadcastNodeNumber32) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    return from_node_number32(acc);
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return node_num_32_.is_valid() && node_num_32_.raw() != kBroadcastNodeNumber32 &&
           node_num_64_.is_valid();
  }

  [[nodiscard]] constexpr NodeNumber32 node_number_32() const noexcept { return node_num_32_; }
  [[nodiscard]] constexpr NodeNumber64 node_number_64() const noexcept { return node_num_64_; }
  [[nodiscard]] constexpr KeyTrustState trust_state() const noexcept { return trust_state_; }

  constexpr void set_trust_state(KeyTrustState state) noexcept { trust_state_ = state; }

  [[nodiscard]] constexpr bool has_ed25519_signing_key() const noexcept {
    return has_ed25519_key_;
  }
  [[nodiscard]] constexpr bool has_x25519_encryption_key() const noexcept {
    return has_x25519_key_;
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t, kEd25519PublicKeyBytes>
  ed25519_signing_public_key() const noexcept {
    return std::span<const std::uint8_t, kEd25519PublicKeyBytes>{ed25519_public_key_};
  }

  [[nodiscard]] constexpr std::span<const std::uint8_t, kX25519PublicKeyBytes>
  x25519_encryption_public_key() const noexcept {
    return std::span<const std::uint8_t, kX25519PublicKeyBytes>{x25519_public_key_};
  }

  // Returns true when both identities address the same logical node slot on the air (even if one
  // was recorded before its public key arrived via NODEINFO / ContactAdvertisement).
  [[nodiscard]] constexpr bool matches_node_address(const NodeIdentity& other) const noexcept {
    if (!is_valid() || !other.is_valid()) {
      return false;
    }
    if (has_ed25519_key_ && other.has_ed25519_key_) {
      return ed25519_public_key_ == other.ed25519_public_key_;
    }
    return node_num_32_ == other.node_num_32_;
  }

  // Detects Trust-On-First-Use (TOFU) public-key mismatch (key spoofing or hardware key reset).
  [[nodiscard]] constexpr bool has_conflicting_public_key(
      const NodeIdentity& observed) const noexcept {
    if (has_ed25519_key_ && observed.has_ed25519_key_ &&
        ed25519_public_key_ != observed.ed25519_public_key_) {
      return true;
    }
    if (has_x25519_key_ && observed.has_x25519_key_ &&
        x25519_public_key_ != observed.x25519_public_key_) {
      return true;
    }
    return false;
  }

  // TOFU-aware X25519 key attachment: pins the key on first observation, preserves trust if
  // identical, and raises `KeyTrustState::KeyConflictAlert` without overwriting if a different
  // X25519 key was already pinned for this node.
  constexpr KeyTrustState observe_x25519_public_key(
      std::span<const std::uint8_t, kX25519PublicKeyBytes> observed_key,
      KeyTrustState initial_tofu_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    if (has_x25519_key_) {
      for (std::size_t i = 0U; i < kX25519PublicKeyBytes; ++i) {
        if (x25519_public_key_[i] != observed_key[i]) {
          trust_state_ = KeyTrustState::KeyConflictAlert;
          return trust_state_;
        }
      }
      if (trust_state_ == KeyTrustState::UnverifiedNoPublicKey) {
        trust_state_ = initial_tofu_trust;
      }
      return trust_state_;
    }
    for (std::size_t i = 0U; i < kX25519PublicKeyBytes; ++i) {
      x25519_public_key_[i] = observed_key[i];
    }
    has_x25519_key_ = true;
    if (trust_state_ == KeyTrustState::UnverifiedNoPublicKey) {
      trust_state_ = initial_tofu_trust;
    }
    return trust_state_;
  }

  constexpr KeyTrustState observe_ed25519_public_key(
      std::span<const std::uint8_t, kEd25519PublicKeyBytes> observed_key,
      KeyTrustState initial_tofu_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    if (has_ed25519_key_) {
      for (std::size_t i = 0U; i < kEd25519PublicKeyBytes; ++i) {
        if (ed25519_public_key_[i] != observed_key[i]) {
          trust_state_ = KeyTrustState::KeyConflictAlert;
          return trust_state_;
        }
      }
      if (trust_state_ == KeyTrustState::UnverifiedNoPublicKey) {
        trust_state_ = initial_tofu_trust;
      }
      return trust_state_;
    }
    for (std::size_t i = 0U; i < kEd25519PublicKeyBytes; ++i) {
      ed25519_public_key_[i] = observed_key[i];
    }
    has_ed25519_key_ = true;
    if (trust_state_ == KeyTrustState::UnverifiedNoPublicKey) {
      trust_state_ = initial_tofu_trust;
    }
    return trust_state_;
  }

  // Merges newly observed peer public keys under TOFU rules, flagging `KeyConflictAlert` if either
  // Ed25519 or X25519 disagrees with an already-pinned key.
  constexpr KeyTrustState observe_peer_keys(const NodeIdentity& observed) noexcept {
    if (has_conflicting_public_key(observed)) {
      trust_state_ = KeyTrustState::KeyConflictAlert;
      return trust_state_;
    }
    if (observed.has_ed25519_key_) {
      (void)observe_ed25519_public_key(observed.ed25519_signing_public_key());
    }
    if (observed.has_x25519_key_) {
      (void)observe_x25519_public_key(observed.x25519_encryption_public_key());
    }
    return trust_state_;
  }

  // Attaches an X25519 key while enforcing TOFU conflict detection if a different X25519 key was
  // already bound to this `NodeIdentity`.
  constexpr void attach_x25519_public_key(
      std::span<const std::uint8_t, kX25519PublicKeyBytes> key_bytes,
      KeyTrustState updated_trust = KeyTrustState::TrustOnFirstUse) noexcept {
    if (has_x25519_key_) {
      for (std::size_t i = 0U; i < kX25519PublicKeyBytes; ++i) {
        if (x25519_public_key_[i] != key_bytes[i]) {
          trust_state_ = KeyTrustState::KeyConflictAlert;
          return;
        }
      }
      trust_state_ = updated_trust;
      return;
    }
    for (std::size_t i = 0U; i < kX25519PublicKeyBytes; ++i) {
      x25519_public_key_[i] = key_bytes[i];
    }
    has_x25519_key_ = true;
    trust_state_ = updated_trust;
  }

  // Explicit user-confirmed key replacement after out-of-band fingerprint re-verification.
  constexpr void rotate_verified_x25519_public_key(
      std::span<const std::uint8_t, kX25519PublicKeyBytes> replacement_key,
      KeyTrustState verified_trust = KeyTrustState::VerifiedOutOfBand) noexcept {
    for (std::size_t i = 0U; i < kX25519PublicKeyBytes; ++i) {
      x25519_public_key_[i] = replacement_key[i];
    }
    has_x25519_key_ = true;
    trust_state_ = verified_trust;
  }

  // MeshCore 1-byte deterministic repeater path-hash identifier (leading byte of Ed25519 key).
  [[nodiscard]] constexpr std::uint8_t meshcore_path_hash_byte() const noexcept {
    if (has_ed25519_key_) {
      return ed25519_public_key_[0];
    }
    return static_cast<std::uint8_t>((node_num_32_.raw() >> 24U) & 0xFFU);
  }

  // Formats `!a1b2c3d4` short hex ID for compact list rows and chat headers.
  [[nodiscard]] foundation::StaticString<10> format_short_hex_id() const noexcept {
    static constexpr char kLowerHex[] = "0123456789abcdef";
    foundation::StaticString<10> out{};
    (void)out.append_char('!');
    const std::uint32_t v = node_num_32_.raw();
    for (int shift = 28; shift >= 0; shift -= 4) {
      (void)out.append_char(kLowerHex[(v >> static_cast<unsigned>(shift)) & 0xFU]);
    }
    return out;
  }

  // Computes a human-verifiable `XXXX-XXXX-XXXX-XXXX` 64-bit FNV-1a key fingerprint over both
  // public keys for out-of-band contact verification on the 320x240 screen.
  [[nodiscard]] foundation::StaticString<20> format_key_fingerprint() const noexcept {
    foundation::StaticString<20> out{};
    if (!has_ed25519_key_ && !has_x25519_key_) {
      (void)out.assign("NO-PUBLIC-KEY");
      return out;
    }

    std::array<std::uint8_t, kEd25519PublicKeyBytes + kX25519PublicKeyBytes> material{};
    std::size_t len = 0U;
    if (has_ed25519_key_) {
      for (std::size_t i = 0U; i < kEd25519PublicKeyBytes; ++i) {
        material[len++] = ed25519_public_key_[i];
      }
    }
    if (has_x25519_key_) {
      for (std::size_t i = 0U; i < kX25519PublicKeyBytes; ++i) {
        material[len++] = x25519_public_key_[i];
      }
    }
    const std::uint64_t digest =
        foundation::hash_bytes_fnv1a_64(std::span<const std::uint8_t>{material.data(), len});
    for (int group = 3; group >= 0; --group) {
      const std::uint64_t chunk16 = (digest >> static_cast<unsigned>(group * 16)) & 0xFFFFULL;
      (void)out.append_hex(chunk16, 4U);
      if (group > 0) {
        (void)out.append_char('-');
      }
    }
    return out;
  }

  [[nodiscard]] constexpr bool operator==(const NodeIdentity& other) const noexcept {
    if (node_num_64_ != other.node_num_64_ || node_num_32_ != other.node_num_32_ ||
        has_ed25519_key_ != other.has_ed25519_key_ ||
        has_x25519_key_ != other.has_x25519_key_) {
      return false;
    }
    if (has_ed25519_key_ && ed25519_public_key_ != other.ed25519_public_key_) {
      return false;
    }
    if (has_x25519_key_ && x25519_public_key_ != other.x25519_public_key_) {
      return false;
    }
    return true;
  }

 private:
  NodeNumber64 node_num_64_{};
  NodeNumber32 node_num_32_{};
  std::array<std::uint8_t, kEd25519PublicKeyBytes> ed25519_public_key_{};
  std::array<std::uint8_t, kX25519PublicKeyBytes> x25519_public_key_{};
  bool has_ed25519_key_{false};
  bool has_x25519_key_{false};
  KeyTrustState trust_state_{KeyTrustState::UnverifiedNoPublicKey};
};

}  // namespace gbx::api::mesh_radio

namespace gbx::foundation {

template <>
struct DefaultHasher<gbx::api::mesh_radio::NodeIdentity> {
  static constexpr std::uint64_t hash(const gbx::api::mesh_radio::NodeIdentity& key) noexcept {
    std::uint64_t h = hash_u64(key.node_number_64().raw() ^
                               (static_cast<std::uint64_t>(key.node_number_32().raw()) << 17U));
    h ^= hash_u64(static_cast<std::uint64_t>(key.has_ed25519_signing_key() ? 0xED25519ULL : 0ULL) ^
                  static_cast<std::uint64_t>(key.has_x25519_encryption_key() ? 0x25519ULL : 0ULL));
    if (key.has_ed25519_signing_key()) {
      const std::uint64_t ed_h = hash_bytes_fnv1a_64(key.ed25519_signing_public_key());
      h ^= hash_u64(ed_h + 0x9E3779B97F4A7C15ULL + (h << 6U) + (h >> 2U));
    }
    if (key.has_x25519_encryption_key()) {
      const std::uint64_t x_h = hash_bytes_fnv1a_64(key.x25519_encryption_public_key());
      h ^= hash_u64(x_h + 0xBF58476D1CE4E5B9ULL + (h << 6U) + (h >> 2U));
    }
    return h;
  }
};

}  // namespace gbx::foundation

namespace gbx::api::mesh_radio::detail::identity_checks {

consteval bool verify_identity_invariants() noexcept {
  constexpr NodeIdentity num_only = NodeIdentity::from_node_number32(0xA1B2C3D4U);
  if (num_only.node_number_32().raw() != 0xA1B2C3D4U) {
    return false;
  }

  std::array<std::uint8_t, kX25519PublicKeyBytes> x_pk_a{};
  x_pk_a[0] = 0x11U;
  x_pk_a[31] = 0xAAU;

  std::array<std::uint8_t, kX25519PublicKeyBytes> x_pk_b = x_pk_a;
  x_pk_b[31] = 0xBBU;

  // Reject bogus Meshtastic NodeNumber derivation from bare X25519 public key bytes:
  NodeIdentity rejected{};
  if (NodeIdentity::try_from_public_keys({}, x_pk_a, rejected).is_ok()) {
    return false;
  }

  // Pair explicit MAC-derived NodeNumber32 with X25519 public key:
  NodeIdentity mt_a{};
  NodeIdentity mt_b{};
  if (!NodeIdentity::try_from_node_number_with_x25519(0xA1B2C3D4U, x_pk_a, mt_a).is_ok() ||
      !NodeIdentity::try_from_node_number_with_x25519(0xA1B2C3D4U, x_pk_b, mt_b).is_ok()) {
    return false;
  }
  if (mt_a == num_only || mt_a == mt_b) {
    return false;
  }
  if (!mt_a.matches_node_address(num_only) || !mt_a.has_conflicting_public_key(mt_b)) {
    return false;
  }

  // Transitivity & hash consistency for identical Ed25519 prefix with distinct trailing key bytes:
  std::array<std::uint8_t, kEd25519PublicKeyBytes> ed1{};
  ed1[0] = 0x01U;
  ed1[1] = 0x02U;
  ed1[2] = 0x03U;
  ed1[3] = 0x04U;
  ed1[4] = 0xA1U;
  ed1[5] = 0xB2U;
  ed1[6] = 0xC3U;
  ed1[7] = 0xD4U;
  ed1[31] = 0x10U;
  std::array<std::uint8_t, kEd25519PublicKeyBytes> ed2 = ed1;
  ed2[31] = 0x20U;

  NodeIdentity mc1{};
  NodeIdentity mc1_dup{};
  NodeIdentity mc2{};
  if (!NodeIdentity::try_from_ed25519_public_key(ed1, mc1).is_ok() ||
      !NodeIdentity::try_from_ed25519_public_key(ed1, mc1_dup).is_ok() ||
      !NodeIdentity::try_from_ed25519_public_key(ed2, mc2).is_ok()) {
    return false;
  }
  const NodeIdentity plain_same_num =
      NodeIdentity::from_node_number32(mc1.node_number_32().raw(), mc1.node_number_64().raw());
  if (mc1 == plain_same_num || plain_same_num == mc2 || mc1 == mc2 || !(mc1 == mc1_dup)) {
    return false;
  }
  if (foundation::DefaultHasher<NodeIdentity>::hash(mc1) !=
      foundation::DefaultHasher<NodeIdentity>::hash(mc1_dup)) {
    return false;
  }

  // TOFU conflict detection refuses silent clobbering of an already-pinned X25519 key:
  NodeIdentity tofu_peer = mt_a;
  tofu_peer.attach_x25519_public_key(
      std::span<const std::uint8_t, kX25519PublicKeyBytes>{x_pk_b});
  if (tofu_peer.trust_state() != KeyTrustState::KeyConflictAlert) {
    return false;
  }
  if (tofu_peer.x25519_encryption_public_key()[31] != 0xAAU) {
    return false;
  }
  return true;
}

static_assert(verify_identity_invariants());

}  // namespace gbx::api::mesh_radio::detail::identity_checks
