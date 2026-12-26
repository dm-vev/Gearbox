/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSystem
 * File:   DescriptorHandle.hpp
 *
 * Layer 2 process, thread, clock, event loop, and shared-memory API header for descriptor handle.
 * Primary types: KernelObjectIdTag, ObjectKind, HandleRight, HandleRights.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstdint>
#include <utility>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::system {

// Opaque 32-bit generation-tagged user-space kernel handle token:
//   bits [15:0]  : process handle table slot index
//   bits [27:16] : 12-bit monotonic generation counter (detects use-after-close)
//   bits [31:28] : per-handle structural flags (e.g. non-inheritable, fixed slot)
using RawHandleValue = std::uint32_t;
inline constexpr RawHandleValue kInvalidRawHandle = 0U;

struct KernelObjectIdTag {};
using KernelObjectId = foundation::StrongId<KernelObjectIdTag, std::uint32_t>;

// Pure kernel object classification observed via handle inspection.
enum class ObjectKind : std::uint16_t {
  None = 0,
  Job = 1,
  Process = 2,
  Thread = 3,
  SharedMemory = 4,
  WaitSet = 5,
  Timer = 6,
  Channel = 7,
  Port = 8,
  OpenFile = 9,
  MountNamespace = 10,
  ResourceEndpoint = 11,
  DynamicLibrary = 12,
  Event = 13,
  EventPair = 14,
  Semaphore = 15,
  Interrupt = 16,
  Pager = 17,
  FileSystemWatch = 18,
};

// Fine-grained capability rights attached to each DescriptorHandle.
// Rights can only be monotonically attenuated during duplicate/replace/transfer, never escalated.
enum class HandleRight : std::uint32_t {
  None = 0U,
  Duplicate = (1U << 0),
  Transfer = (1U << 1),
  Read = (1U << 2),
  Write = (1U << 3),
  Execute = (1U << 4),
  MapRead = (1U << 5),
  MapWrite = (1U << 6),
  MapExecute = (1U << 7),
  Wait = (1U << 8),
  Signal = (1U << 9),
  Inspect = (1U << 10),
  Control = (1U << 11),
  ManageJob = (1U << 12),
  ManageProcess = (1U << 13),
  ManageThread = (1U << 14),
  Seal = (1U << 15),
  PinDma = (1U << 16),
};

// Typed rights mask supporting both `HandleRight::Read` and `HandleRights::Read` ergonomics.
class HandleRights : public foundation::Flags<HandleRight> {
 public:
  using Base = foundation::Flags<HandleRight>;
  using Base::Base;

  constexpr HandleRights() noexcept = default;
  constexpr HandleRights(Base base_flags) noexcept : Base(base_flags) {}

  static constexpr HandleRight None = HandleRight::None;
  static constexpr HandleRight Duplicate = HandleRight::Duplicate;
  static constexpr HandleRight Transfer = HandleRight::Transfer;
  static constexpr HandleRight Read = HandleRight::Read;
  static constexpr HandleRight Write = HandleRight::Write;
  static constexpr HandleRight Execute = HandleRight::Execute;
  static constexpr HandleRight MapRead = HandleRight::MapRead;
  static constexpr HandleRight MapWrite = HandleRight::MapWrite;
  static constexpr HandleRight MapExecute = HandleRight::MapExecute;
  static constexpr HandleRight Wait = HandleRight::Wait;
  static constexpr HandleRight Signal = HandleRight::Signal;
  static constexpr HandleRight Inspect = HandleRight::Inspect;
  static constexpr HandleRight Control = HandleRight::Control;
  static constexpr HandleRight ManageJob = HandleRight::ManageJob;
  static constexpr HandleRight ManageProcess = HandleRight::ManageProcess;
  static constexpr HandleRight ManageThread = HandleRight::ManageThread;
  static constexpr HandleRight Seal = HandleRight::Seal;
  static constexpr HandleRight PinDma = HandleRight::PinDma;

  [[nodiscard]] static constexpr HandleRights same_rights() noexcept {
    return HandleRights{0xFFFFFFFFU};
  }

  [[nodiscard]] static constexpr HandleRights default_channel_rights() noexcept {
    return HandleRights{HandleRight::Duplicate} | HandleRights{HandleRight::Transfer} |
           HandleRights{HandleRight::Read} | HandleRights{HandleRight::Write} |
           HandleRights{HandleRight::Wait} | HandleRights{HandleRight::Signal} |
           HandleRights{HandleRight::Inspect};
  }

  [[nodiscard]] static constexpr HandleRights default_memory_rights() noexcept {
    return HandleRights{HandleRight::Duplicate} | HandleRights{HandleRight::Transfer} |
           HandleRights{HandleRight::Read} | HandleRights{HandleRight::Write} |
           HandleRights{HandleRight::MapRead} | HandleRights{HandleRight::MapWrite} |
           HandleRights{HandleRight::Inspect} | HandleRights{HandleRight::Seal};
  }

  [[nodiscard]] constexpr bool is_attenuation_of(HandleRights parent_rights) const noexcept {
    if (bits() == same_rights().bits()) {
      return true;
    }
    return parent_rights.has_all(*this);
  }

  [[nodiscard]] constexpr HandleRights operator|(HandleRights rhs) const noexcept {
    return HandleRights{static_cast<Base>(*this) | static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr HandleRights operator&(HandleRights rhs) const noexcept {
    return HandleRights{static_cast<Base>(*this) & static_cast<Base>(rhs)};
  }

  [[nodiscard]] constexpr HandleRights operator~() const noexcept {
    return HandleRights{~static_cast<Base>(*this)};
  }

  constexpr HandleRights& operator|=(HandleRights rhs) noexcept {
    static_cast<Base&>(*this) |= static_cast<Base>(rhs);
    return *this;
  }

  constexpr HandleRights& operator&=(HandleRights rhs) noexcept {
    static_cast<Base&>(*this) &= static_cast<Base>(rhs);
    return *this;
  }

  [[nodiscard]] constexpr bool operator==(const HandleRights&) const noexcept = default;
};

[[nodiscard]] constexpr HandleRights operator|(HandleRight lhs, HandleRight rhs) noexcept {
  return HandleRights{lhs} | HandleRights{rhs};
}

[[nodiscard]] constexpr HandleRights operator|(HandleRights lhs, HandleRight rhs) noexcept {
  return lhs | HandleRights{rhs};
}

[[nodiscard]] constexpr HandleRights operator|(HandleRight lhs, HandleRights rhs) noexcept {
  return HandleRights{lhs} | rhs;
}

// Snapshot of a kernel handle's identity, object type, and effective rights.
struct HandleDescriptorInfo {
  RawHandleValue raw_handle{kInvalidRawHandle};
  KernelObjectId object_id{};
  ObjectKind kind{ObjectKind::None};
  HandleRights rights{};

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    return raw_handle != kInvalidRawHandle && object_id.is_valid();
  }
};

class DescriptorHandle;

// Non-owning lightweight view over a live kernel handle token.
// Zero overhead (4 bytes); passes cleanly by value into syscalls, WaitSet registrations, and mappers.
class BorrowedHandle {
 public:
  static constexpr std::uint32_t kSlotIndexMask = 0x0000FFFFU;
  static constexpr std::uint32_t kGenerationShift = 16U;
  static constexpr std::uint32_t kGenerationMask = 0x0FFFU;
  static constexpr std::uint32_t kFlagsShift = 28U;

  constexpr BorrowedHandle() noexcept = default;
  constexpr explicit BorrowedHandle(RawHandleValue raw) noexcept : raw_(raw) {}

  [[nodiscard]] static constexpr BorrowedHandle invalid() noexcept {
    return BorrowedHandle{kInvalidRawHandle};
  }

  [[nodiscard]] static constexpr BorrowedHandle compose_for_testing(
      std::uint16_t slot_index, std::uint16_t generation, std::uint8_t flags = 0U) noexcept {
    const RawHandleValue encoded =
        ((static_cast<RawHandleValue>(flags) & 0x0FU) << kFlagsShift) |
        ((static_cast<RawHandleValue>(generation) & kGenerationMask) << kGenerationShift) |
        (static_cast<RawHandleValue>(slot_index) & kSlotIndexMask);
    return BorrowedHandle{encoded};
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept { return raw_ != kInvalidRawHandle; }
  [[nodiscard]] constexpr explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] constexpr RawHandleValue raw_value() const noexcept { return raw_; }

  [[nodiscard]] constexpr std::uint16_t slot_index() const noexcept {
    return static_cast<std::uint16_t>(raw_ & kSlotIndexMask);
  }

  [[nodiscard]] constexpr std::uint16_t generation() const noexcept {
    return static_cast<std::uint16_t>((raw_ >> kGenerationShift) & kGenerationMask);
  }

  [[nodiscard]] constexpr std::uint8_t handle_flags() const noexcept {
    return static_cast<std::uint8_t>((raw_ >> kFlagsShift) & 0x0FU);
  }

  [[nodiscard]] foundation::Expected<HandleDescriptorInfo> inspect() const noexcept;

  [[nodiscard]] foundation::Expected<DescriptorHandle> duplicate(
      HandleRights attenuated_rights = HandleRights::same_rights()) const noexcept;

  [[nodiscard]] constexpr auto operator<=>(const BorrowedHandle&) const noexcept = default;

 private:
  RawHandleValue raw_{kInvalidRawHandle};
};

// Move-only RAII wrapper owning a live kernel handle slot in the calling process's HandleTable.
// Automatically closes the underlying kernel descriptor on destruction via the System Call Gate.
class DescriptorHandle {
 public:
  DescriptorHandle() noexcept = default;
  explicit DescriptorHandle(RawHandleValue raw) noexcept : raw_(raw) {}

  DescriptorHandle(const DescriptorHandle&) = delete;
  DescriptorHandle& operator=(const DescriptorHandle&) = delete;

  DescriptorHandle(DescriptorHandle&& other) noexcept
      : raw_(std::exchange(other.raw_, kInvalidRawHandle)) {}

  DescriptorHandle& operator=(DescriptorHandle&& other) noexcept {
    if (this != &other) {
      reset();
      raw_ = std::exchange(other.raw_, kInvalidRawHandle);
    }
    return *this;
  }

  ~DescriptorHandle() noexcept { reset(); }

  [[nodiscard]] static DescriptorHandle adopt_raw(RawHandleValue raw) noexcept {
    return DescriptorHandle{raw};
  }

  [[nodiscard]] bool is_valid() const noexcept { return raw_ != kInvalidRawHandle; }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }
  [[nodiscard]] RawHandleValue raw_value() const noexcept { return raw_; }

  [[nodiscard]] BorrowedHandle borrow() const noexcept { return BorrowedHandle{raw_}; }
  [[nodiscard]] operator BorrowedHandle() const noexcept { return BorrowedHandle{raw_}; }

  // Releases ownership of the raw handle token without closing it in the kernel.
  [[nodiscard]] RawHandleValue release() noexcept {
    return std::exchange(raw_, kInvalidRawHandle);
  }

  // Closes any owned handle via the Call Gate and optionally adopts `replacement_raw`.
  foundation::Status reset(RawHandleValue replacement_raw = kInvalidRawHandle) noexcept {
    const RawHandleValue previous = std::exchange(raw_, replacement_raw);
    if (previous != kInvalidRawHandle) {
      return close_raw_handle(previous);
    }
    return foundation::Status::ok();
  }

  void swap(DescriptorHandle& other) noexcept { std::swap(raw_, other.raw_); }

  // Creates a new independent handle referencing the same kernel object with equal or reduced rights.
  [[nodiscard]] foundation::Expected<DescriptorHandle> duplicate(
      HandleRights attenuated_rights = HandleRights::same_rights()) const noexcept {
    return borrow().duplicate(attenuated_rights);
  }

  // Atomically replaces this handle in-place with an attenuated-rights handle, invalidating the old
  // generation without leaving a window where neither handle exists.
  [[nodiscard]] foundation::Expected<DescriptorHandle> replace_rights(
      HandleRights attenuated_rights) && noexcept;

  // In-place rights attenuation convenience wrapper mutating `this` on success.
  [[nodiscard]] foundation::Status attenuate_in_place(HandleRights attenuated_rights) noexcept;

  [[nodiscard]] foundation::Expected<HandleDescriptorInfo> inspect() const noexcept {
    return borrow().inspect();
  }

 private:
  [[nodiscard]] static foundation::Status close_raw_handle(RawHandleValue raw) noexcept;

  RawHandleValue raw_{kInvalidRawHandle};
};

}  // namespace gbx::api::system
