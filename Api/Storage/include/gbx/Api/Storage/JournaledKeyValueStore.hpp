/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   JournaledKeyValueStore.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for journaled key value store.
 * Primary types: JournalStoreOptions, JournalStoreStats, JournalLookupKey, JournalLookupKeyHasher.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Storage/AdvisoryFileLock.hpp"
#include "gbx/Api/Storage/AtomicFileCommitter.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedHashMap.hpp"
#include "gbx/Foundation/Function.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::storage {

struct JournalStoreOptions {
  bool sync_on_every_mutation{false};
  bool auto_truncate_torn_tail{true};
  bool acquire_exclusive_lock{true};
  foundation::Duration lock_wait_timeout{foundation::Duration::zero()};
  std::uint32_t auto_compact_dead_records_threshold{128U};
  PermissionMask file_permissions{PermissionMask::default_file()};
};

struct JournalStoreStats {
  std::size_t live_keys{0U};
  std::size_t max_keys_capacity{0U};
  std::uint64_t next_sequence_number{1ULL};
  std::uint64_t journal_file_bytes{0ULL};
  std::uint32_t dead_or_overwritten_records{0U};
  std::uint64_t recovered_torn_tail_bytes{0ULL};
  std::uint32_t compaction_generation{1U};
  foundation::Status last_compaction_status{foundation::Status::ok()};
};

namespace detail {

template <std::size_t MaxKeyBytes>
struct JournalLookupKey {
  foundation::StaticString<MaxKeyBytes> text{};

  [[nodiscard]] bool operator==(const JournalLookupKey& other) const noexcept {
    return text.view() == other.text.view();
  }
};

template <std::size_t MaxKeyBytes>
struct JournalLookupKeyHasher {
  [[nodiscard]] static std::uint64_t hash(const JournalLookupKey<MaxKeyBytes>& key) noexcept {
    return foundation::hash_fnv1a_64(key.text.view());
  }
};

}  // namespace detail

// Lightweight deterministic zero-heap append-log + IEEE CRC32 journaled embedded key-value store
// on `/sd` or `/flash/config` for crash-safe sync cursors, message indices, and local state.
//
// Architectural guarantees for 16 KB ESP32-S3 thread stacks:
//   - All streaming reads, CRC32 verifications, and `compact()` value copies operate in fixed
//     256-byte (`kIoChunkBytes`) stack slices — never allocating `MaxValueBytes` or `MaxLiveKeys`
//     scratch arrays on the thread stack.
//   - Exclusive `ScopedFileLock` (`AdvisoryFileLock`) prevents concurrent writer corruption.
//   - Mid-file corruption (a bit flip followed by subsequent committed records) is strictly
//     distinguished from a genuine brownout torn tail and rejected with `IntegrityCheckFailed`
//     without truncating subsequent records.
//   - Failed `compact()` automatically reopens and re-locks the original journal file so the
//     store never wedges, and opportunistic auto-compaction warnings never fail an already-
//     committed `put()`.
template <std::size_t MaxLiveKeys = 128U, std::size_t MaxKeyBytes = 47U,
          std::size_t MaxValueBytes = 512U>
class JournaledKeyValueStore {
  static_assert(MaxLiveKeys >= 4U && ((MaxLiveKeys & (MaxLiveKeys - 1U)) == 0U),
                "JournaledKeyValueStore MaxLiveKeys must be a power of two >= 4");
  static_assert(MaxKeyBytes >= 7U && MaxKeyBytes <= 255U,
                "JournaledKeyValueStore MaxKeyBytes must be in 7..255");
  static_assert(MaxValueBytes >= 16U && MaxValueBytes <= 16384U,
                "JournaledKeyValueStore MaxValueBytes must be in 16..16384");

  static constexpr std::size_t kHashSlotCapacity = MaxLiveKeys * 2U;
  static constexpr std::size_t kIoChunkBytes = 256U;

 public:
  static constexpr std::uint32_t kSuperblockMagic = 0x564B4247U;  // "GBKV" LE
  static constexpr std::uint16_t kFormatVersion = 1U;
  static constexpr std::size_t kSuperblockBytes = 32U;
  static constexpr std::uint32_t kRecordMagic = 0x3152564BU;      // "KVR1" LE
  static constexpr std::size_t kRecordHeaderBytes = 24U;

  using EntryVisitor =
      foundation::FunctionView<bool(std::string_view key, std::uint32_t value_bytes)>;

  JournaledKeyValueStore() noexcept = default;
  JournaledKeyValueStore(const JournaledKeyValueStore&) = delete;
  JournaledKeyValueStore& operator=(const JournaledKeyValueStore&) = delete;

  JournaledKeyValueStore(JournaledKeyValueStore&&) noexcept = default;
  JournaledKeyValueStore& operator=(JournaledKeyValueStore&&) noexcept = default;
  ~JournaledKeyValueStore() noexcept { (void)close(); }

  // Opens (or initializes) the journal file at `journal_path`, acquires an exclusive advisory
  // file lock, and replays its CRC32 log.
  [[nodiscard]] static foundation::Expected<JournaledKeyValueStore> open(
      const Path& journal_path, const JournalStoreOptions& options = {}) noexcept {
    JournaledKeyValueStore store{};
    const foundation::Status st = store.open_in_place(journal_path, options);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return store;
  }

  [[nodiscard]] foundation::Status open_in_place(
      const Path& journal_path, const JournalStoreOptions& options = {}) noexcept {
    (void)close();
    index_map_.clear();
    live_count_ = 0U;
    next_sequence_ = 1ULL;
    write_offset_ = 0ULL;
    dead_records_ = 0U;
    recovered_tail_bytes_ = 0ULL;
    generation_ = 1U;
    last_compaction_status_ = foundation::Status::ok();
    path_ = journal_path;
    options_ = options;

    File opened_file{};
    ScopedFileLock acquired_lock{};
    const foundation::Status open_st = open_and_lock_journal_file(opened_file, acquired_lock);
    if (!open_st.is_ok()) {
      return open_st;
    }
    journal_file_ = std::move(opened_file);
    exclusive_lock_ = std::move(acquired_lock);

    const auto attr = journal_file_.attributes();
    if (!attr.has_value()) {
      const foundation::Status err = attr.error();
      (void)close();
      return err;
    }

    foundation::Status init_st = foundation::Status::ok();
    if (attr.value().size_bytes == 0ULL) {
      init_st = write_fresh_superblock();
    } else {
      init_st = replay_existing_journal(attr.value().size_bytes);
    }
    if (!init_st.is_ok()) {
      (void)close();
    }
    return init_st;
  }

  foundation::Status close() noexcept {
    (void)exclusive_lock_.unlock();
    return journal_file_.close();
  }

  [[nodiscard]] bool is_open() const noexcept { return journal_file_.is_open(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }
  [[nodiscard]] bool is_exclusively_locked() const noexcept { return exclusive_lock_.is_locked(); }
  [[nodiscard]] const Path& path() const noexcept { return path_; }
  [[nodiscard]] std::size_t size() const noexcept { return live_count_; }
  [[nodiscard]] bool empty() const noexcept { return live_count_ == 0U; }
  [[nodiscard]] foundation::Status last_compaction_status() const noexcept {
    return last_compaction_status_;
  }

  [[nodiscard]] JournalStoreStats stats() const noexcept {
    return JournalStoreStats{
        live_count_,
        MaxLiveKeys,
        next_sequence_,
        write_offset_,
        dead_records_,
        recovered_tail_bytes_,
        generation_,
        last_compaction_status_,
    };
  }

  [[nodiscard]] bool contains(std::string_view key) const noexcept {
    KeyType lookup{};
    if (!make_lookup_key(key, lookup)) {
      return false;
    }
    return index_map_.find(lookup) != nullptr;
  }

  // Appends a CRC32-protected `Put` record to the journal and updates the O(1) in-memory index.
  // Once appended, opportunistic auto-compaction errors are recorded in `last_compaction_status()`
  // without failing the already-committed mutation.
  [[nodiscard]] foundation::Status put(std::string_view key,
                                       std::span<const std::uint8_t> value) noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidState;
    }
    if (value.size() > MaxValueBytes) {
      return foundation::StatusCode::MessageTooLarge;
    }
    KeyType lookup{};
    if (!make_lookup_key(key, lookup)) {
      return foundation::StatusCode::InvalidArgument;
    }

    const std::size_t* existing_slot = index_map_.find(lookup);
    if (existing_slot == nullptr && live_count_ >= MaxLiveKeys) {
      return foundation::StatusCode::QuotaExceeded;
    }

    const std::uint64_t seq = next_sequence_;
    std::uint64_t value_disk_offset = 0ULL;
    const foundation::Status append_st =
        append_record_frame(RecordOp::Put, key, value, seq, value_disk_offset);
    if (!append_st.is_ok()) {
      return append_st;
    }
    ++next_sequence_;

    const std::uint32_t val_crc = foundation::crc32_ieee(value.data(), value.size());
    if (existing_slot != nullptr) {
      LiveEntry& entry = entries_[*existing_slot];
      entry.value_offset = value_disk_offset;
      entry.value_length = static_cast<std::uint32_t>(value.size());
      entry.value_crc32 = val_crc;
      entry.sequence = seq;
      ++dead_records_;
    } else {
      const std::size_t new_idx = live_count_;
      entries_[new_idx].key = lookup;
      entries_[new_idx].value_offset = value_disk_offset;
      entries_[new_idx].value_length = static_cast<std::uint32_t>(value.size());
      entries_[new_idx].value_crc32 = val_crc;
      entries_[new_idx].sequence = seq;
      if (!index_map_.insert_or_assign(lookup, new_idx)) {
        return foundation::StatusCode::InternalError;
      }
      ++live_count_;
    }

    if (needs_compaction()) {
      last_compaction_status_ = compact();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status put_string(std::string_view key,
                                              std::string_view utf8_value) noexcept {
    const auto raw = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(utf8_value.data()), utf8_value.size()};
    return put(key, raw);
  }

  [[nodiscard]] foundation::Status put_u64(std::string_view key,
                                           std::uint64_t numeric_value) noexcept {
    std::uint8_t encoded[8]{};
    foundation::write_little_endian_u64(encoded, numeric_value);
    return put(key, encoded);
  }

  // Reads the latest committed value for `key` into `out_value` and verifies its stored CRC32.
  [[nodiscard]] foundation::Expected<std::size_t> get(
      std::string_view key, std::span<std::uint8_t> out_value) const noexcept {
    if (!is_open()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    KeyType lookup{};
    if (!make_lookup_key(key, lookup)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t* slot_ptr = index_map_.find(lookup);
    if (slot_ptr == nullptr) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }

    const LiveEntry& meta = entries_[*slot_ptr];
    if (out_value.size() < meta.value_length) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    if (meta.value_length == 0U) {
      return std::size_t{0U};
    }

    const auto target_span = out_value.subspan(0U, meta.value_length);
    const foundation::Status rd_st = read_exact_at(journal_file_, meta.value_offset, target_span);
    if (!rd_st.is_ok()) {
      return foundation::unexpected(rd_st);
    }

    const std::uint32_t actual_crc =
        foundation::crc32_ieee(target_span.data(), target_span.size());
    if (actual_crc != meta.value_crc32) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
    }
    return static_cast<std::size_t>(meta.value_length);
  }

  // Stack-safe streaming string reader using a fixed 256-byte chunk (never allocating
  // `MaxValueBytes` on 16 KB ESP32-S3 stacks).
  template <std::size_t OutCapacity>
  [[nodiscard]] foundation::Status get_string(
      std::string_view key, foundation::StaticString<OutCapacity>& out_text) const noexcept {
    out_text.clear();
    if (!is_open()) {
      return foundation::StatusCode::InvalidState;
    }
    KeyType lookup{};
    if (!make_lookup_key(key, lookup)) {
      return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t* slot_ptr = index_map_.find(lookup);
    if (slot_ptr == nullptr) {
      return foundation::StatusCode::NotFound;
    }

    const LiveEntry& meta = entries_[*slot_ptr];
    if (meta.value_length > OutCapacity) {
      return foundation::StatusCode::BufferTooSmall;
    }
    if (meta.value_length == 0U) {
      return foundation::Status::ok();
    }

    std::uint32_t computed_crc = 0U;
    const foundation::Status crc_st = compute_disk_slice_crc32(
        journal_file_, meta.value_offset, meta.value_length, computed_crc);
    if (!crc_st.is_ok()) {
      return crc_st;
    }
    if (computed_crc != meta.value_crc32) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }

    std::array<std::uint8_t, kIoChunkBytes> chunk{};
    std::uint32_t remaining = meta.value_length;
    std::uint64_t pos = meta.value_offset;
    while (remaining > 0U) {
      const std::size_t step = (remaining < kIoChunkBytes) ? remaining : kIoChunkBytes;
      const auto slice = std::span<std::uint8_t>{chunk.data(), step};
      const foundation::Status rd_st = read_exact_at(journal_file_, pos, slice);
      if (!rd_st.is_ok()) {
        out_text.clear();
        return rd_st;
      }
      for (std::size_t i = 0U; i < step; ++i) {
        if (!out_text.append_char(static_cast<char>(slice[i]))) {
          out_text.clear();
          return foundation::StatusCode::BufferTooSmall;
        }
      }
      pos += step;
      remaining -= static_cast<std::uint32_t>(step);
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Expected<std::uint64_t> get_u64(std::string_view key) const noexcept {
    std::uint8_t encoded[8]{};
    const auto len_res = get(key, encoded);
    if (!len_res.has_value()) {
      return foundation::unexpected(len_res.error());
    }
    if (len_res.value() != 8U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return foundation::read_little_endian_u64(encoded);
  }

  // Appends a `DeleteTombstone` frame and removes `key` from the live index in O(1).
  [[nodiscard]] foundation::Status remove(std::string_view key) noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidState;
    }
    KeyType lookup{};
    if (!make_lookup_key(key, lookup)) {
      return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t* slot_ptr = index_map_.find(lookup);
    if (slot_ptr == nullptr) {
      return foundation::StatusCode::NotFound;
    }

    std::uint64_t unused_val_offset = 0ULL;
    const foundation::Status append_st =
        append_record_frame(RecordOp::DeleteTombstone, key, {}, next_sequence_, unused_val_offset);
    if (!append_st.is_ok()) {
      return append_st;
    }
    ++next_sequence_;
    erase_dense_index(*slot_ptr);
    dead_records_ += 2U;
    if (needs_compaction()) {
      last_compaction_status_ = compact();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status sync() const noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidState;
    }
    return journal_file_.sync_all();
  }

  [[nodiscard]] bool needs_compaction() const noexcept {
    return options_.auto_compact_dead_records_threshold > 0U &&
           dead_records_ >= options_.auto_compact_dead_records_threshold;
  }

  // Stack-bounded (`<= 256`B chunk) crash-safe journal compaction via `AtomicFileCommitter`.
  // Keeps `journal_file_` open across staging, and if `committer.commit()` fails after closing
  // for directory replacement, immediately reopens and re-locks the untouched original journal so
  // the store never wedges.
  [[nodiscard]] foundation::Status compact() noexcept {
    if (!is_open()) {
      return foundation::StatusCode::InvalidState;
    }

    auto committer_res = AtomicFileCommitter::begin(path_, options_.file_permissions);
    if (!committer_res.has_value()) {
      last_compaction_status_ = committer_res.error();
      return committer_res.error();
    }
    AtomicFileCommitter& committer = committer_res.value();

    const std::uint32_t next_gen = generation_ + 1U;
    std::array<std::uint8_t, kSuperblockBytes> super_buf{};
    encode_superblock(next_gen, super_buf);
    if (const foundation::Status sb_st = committer.write_chunk(super_buf); !sb_st.is_ok()) {
      last_compaction_status_ = sb_st;
      return sb_st;
    }

    std::uint64_t compacted_cursor = kSuperblockBytes;
    for (std::size_t idx = 0U; idx < live_count_; ++idx) {
      const LiveEntry& entry = entries_[idx];
      const std::string_view key_sv = entry.key.text.view();

      std::array<std::uint8_t, kRecordHeaderBytes> hdr{};
      foundation::write_little_endian_u32(hdr.data() + 0U, kRecordMagic);
      hdr[4] = static_cast<std::uint8_t>(RecordOp::Put);
      hdr[5] = 0U;
      foundation::write_little_endian_u16(hdr.data() + 6U,
                                          static_cast<std::uint16_t>(key_sv.size()));
      foundation::write_little_endian_u32(hdr.data() + 8U, entry.value_length);
      foundation::write_little_endian_u64(hdr.data() + 12U, entry.sequence);

      std::uint32_t verified_val_crc = 0U;
      std::uint32_t frame_crc = 0U;
      const foundation::Status verify_st = compute_disk_record_crc32(
          journal_file_, std::span<const std::uint8_t>{hdr.data(), 20U}, key_sv,
          entry.value_offset, entry.value_length, verified_val_crc, frame_crc);
      if (!verify_st.is_ok()) {
        last_compaction_status_ = verify_st;
        return verify_st;
      }
      if (verified_val_crc != entry.value_crc32) {
        last_compaction_status_ = foundation::StatusCode::IntegrityCheckFailed;
        return foundation::StatusCode::IntegrityCheckFailed;
      }
      foundation::write_little_endian_u32(hdr.data() + 20U, frame_crc);

      if (const foundation::Status st1 = committer.write_chunk(hdr); !st1.is_ok()) {
        last_compaction_status_ = st1;
        return st1;
      }
      const auto key_bytes = std::span<const std::uint8_t>{
          reinterpret_cast<const std::uint8_t*>(key_sv.data()), key_sv.size()};
      if (const foundation::Status st2 = committer.write_chunk(key_bytes); !st2.is_ok()) {
        last_compaction_status_ = st2;
        return st2;
      }

      if (entry.value_length > 0U) {
        const foundation::Status copy_st = stream_value_into_committer(
            journal_file_, entry.value_offset, entry.value_length, entry.value_crc32, committer);
        if (!copy_st.is_ok()) {
          last_compaction_status_ = copy_st;
          return copy_st;
        }
      }
      compacted_cursor += kRecordHeaderBytes + key_sv.size() + entry.value_length;
    }

    (void)exclusive_lock_.unlock();
    (void)journal_file_.close();

    const foundation::Status commit_st = committer.commit();
    if (!commit_st.is_ok()) {
      File fallback_file{};
      ScopedFileLock fallback_lock{};
      if (open_and_lock_journal_file(fallback_file, fallback_lock).is_ok()) {
        journal_file_ = std::move(fallback_file);
        exclusive_lock_ = std::move(fallback_lock);
      }
      last_compaction_status_ = commit_st;
      return commit_st;
    }

    File reopened_file{};
    ScopedFileLock reopened_lock{};
    const foundation::Status reopen_st = open_and_lock_journal_file(reopened_file, reopened_lock);
    if (!reopen_st.is_ok()) {
      last_compaction_status_ = reopen_st;
      return reopen_st;
    }
    journal_file_ = std::move(reopened_file);
    exclusive_lock_ = std::move(reopened_lock);

    std::uint64_t offset_cursor = kSuperblockBytes;
    for (std::size_t idx = 0U; idx < live_count_; ++idx) {
      const std::size_t key_len = entries_[idx].key.text.size();
      entries_[idx].value_offset = offset_cursor + kRecordHeaderBytes + key_len;
      offset_cursor += kRecordHeaderBytes + key_len + entries_[idx].value_length;
    }
    write_offset_ = compacted_cursor;
    dead_records_ = 0U;
    generation_ = next_gen;
    last_compaction_status_ = foundation::Status::ok();
    return foundation::Status::ok();
  }

  void for_each_live_key(EntryVisitor visitor) const noexcept {
    if (!visitor) {
      return;
    }
    for (std::size_t idx = 0U; idx < live_count_; ++idx) {
      if (!visitor(entries_[idx].key.text.view(), entries_[idx].value_length)) {
        break;
      }
    }
  }

 private:
  using KeyType = detail::JournalLookupKey<MaxKeyBytes>;
  using KeyHasher = detail::JournalLookupKeyHasher<MaxKeyBytes>;

  enum class RecordOp : std::uint8_t {
    Put = 1,
    DeleteTombstone = 2,
  };

  struct LiveEntry {
    KeyType key{};
    std::uint64_t value_offset{0ULL};
    std::uint32_t value_length{0U};
    std::uint32_t value_crc32{0U};
    std::uint64_t sequence{0ULL};
  };

  [[nodiscard]] foundation::Status open_and_lock_journal_file(
      File& out_file, ScopedFileLock& out_lock) const noexcept {
    OpenOptions open_opts = OpenOptions::read_write_create();
    open_opts.creation_permissions(options_.file_permissions);
    if (options_.sync_on_every_mutation) {
      open_opts.sync_data(true);
    }

    auto opened = File::open(path_, open_opts);
    if (!opened.has_value()) {
      return opened.error();
    }

    if (options_.acquire_exclusive_lock) {
      auto lock_res =
          (options_.lock_wait_timeout.nanoseconds() <= 0)
              ? opened.value().try_lock(LockMode::ExclusiveWrite, FileLockRange::entire_file())
              : opened.value().lock(LockMode::ExclusiveWrite, FileLockRange::entire_file(),
                                    system::SystemClock::deadline_after(options_.lock_wait_timeout));
      if (!lock_res.has_value()) {
        (void)opened.value().close();
        return lock_res.error();
      }
      out_lock = std::move(lock_res.value());
    }
    out_file = std::move(opened.value());
    return foundation::Status::ok();
  }

  [[nodiscard]] static bool make_lookup_key(std::string_view raw_key,
                                            KeyType& out_key) noexcept {
    if (raw_key.empty() || raw_key.size() > MaxKeyBytes) {
      return false;
    }
    out_key.text.clear();
    return out_key.text.assign(raw_key) && (out_key.text.size() == raw_key.size());
  }

  static void encode_superblock(
      std::uint32_t gen, std::span<std::uint8_t, kSuperblockBytes> out_buf) noexcept {
    std::memset(out_buf.data(), 0, kSuperblockBytes);
    foundation::write_little_endian_u32(out_buf.data() + 0U, kSuperblockMagic);
    foundation::write_little_endian_u16(out_buf.data() + 4U, kFormatVersion);
    foundation::write_little_endian_u16(out_buf.data() + 6U,
                                        static_cast<std::uint16_t>(MaxKeyBytes));
    foundation::write_little_endian_u32(out_buf.data() + 8U,
                                        static_cast<std::uint32_t>(MaxValueBytes));
    foundation::write_little_endian_u32(out_buf.data() + 12U, gen);
    const std::uint32_t crc = foundation::crc32_ieee(out_buf.data(), 28U);
    foundation::write_little_endian_u32(out_buf.data() + 28U, crc);
  }

  static void encode_record_header(
      RecordOp op, std::string_view key, std::span<const std::uint8_t> value,
      std::uint64_t sequence, std::span<std::uint8_t, kRecordHeaderBytes> out_hdr) noexcept {
    foundation::write_little_endian_u32(out_hdr.data() + 0U, kRecordMagic);
    out_hdr[4] = static_cast<std::uint8_t>(op);
    out_hdr[5] = 0U;
    foundation::write_little_endian_u16(out_hdr.data() + 6U,
                                        static_cast<std::uint16_t>(key.size()));
    foundation::write_little_endian_u32(out_hdr.data() + 8U,
                                        static_cast<std::uint32_t>(value.size()));
    foundation::write_little_endian_u64(out_hdr.data() + 12U, sequence);

    const std::uint32_t frame_crc = compute_record_crc32(out_hdr.subspan(0U, 20U), key, value);
    foundation::write_little_endian_u32(out_hdr.data() + 20U, frame_crc);
  }

  [[nodiscard]] static std::uint32_t compute_record_crc32(
      std::span<const std::uint8_t> header_prefix_20,
      std::string_view key,
      std::span<const std::uint8_t> value) noexcept {
    std::uint32_t running_state = ~foundation::crc32_ieee(
        header_prefix_20.data(), header_prefix_20.size(), 0xFFFF'FFFFU);
    if (!key.empty()) {
      running_state = ~foundation::crc32_ieee(
          reinterpret_cast<const std::uint8_t*>(key.data()), key.size(), running_state);
    }
    if (!value.empty()) {
      running_state = ~foundation::crc32_ieee(value.data(), value.size(), running_state);
    }
    return ~running_state;
  }

  [[nodiscard]] static foundation::Status read_exact_at(
      const File& src_file, std::uint64_t offset, std::span<std::uint8_t> dst) noexcept {
    std::size_t done = 0U;
    while (done < dst.size()) {
      const auto rd = src_file.read_at(offset + done, dst.subspan(done));
      if (!rd.has_value()) {
        if (rd.error().code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        return rd.error();
      }
      if (rd.value() == 0U) {
        return foundation::StatusCode::MalformedPayload;
      }
      done += rd.value();
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Status compute_disk_slice_crc32(
      const File& src_file, std::uint64_t disk_offset, std::uint32_t byte_length,
      std::uint32_t& out_crc32) noexcept {
    std::array<std::uint8_t, kIoChunkBytes> chunk{};
    std::uint32_t state = 0xFFFF'FFFFU;
    std::uint32_t remaining = byte_length;
    std::uint64_t pos = disk_offset;
    while (remaining > 0U) {
      const std::size_t step = (remaining < kIoChunkBytes) ? remaining : kIoChunkBytes;
      const auto slice = std::span<std::uint8_t>{chunk.data(), step};
      const foundation::Status rd_st = read_exact_at(src_file, pos, slice);
      if (!rd_st.is_ok()) {
        return rd_st;
      }
      state = ~foundation::crc32_ieee(slice.data(), slice.size(), state);
      pos += step;
      remaining -= static_cast<std::uint32_t>(step);
    }
    out_crc32 = ~state;
    return foundation::Status::ok();
  }

  // Streams `[val_offset, val_offset + val_length)` in 256-byte stack chunks, simultaneously
  // computing both `out_value_crc32` and the full record's `out_frame_crc32`.
  [[nodiscard]] static foundation::Status compute_disk_record_crc32(
      const File& src_file, std::span<const std::uint8_t> header_prefix_20,
      std::string_view key, std::uint64_t val_offset, std::uint32_t val_length,
      std::uint32_t& out_value_crc32, std::uint32_t& out_frame_crc32) noexcept {
    std::uint32_t frame_state = ~foundation::crc32_ieee(
        header_prefix_20.data(), header_prefix_20.size(), 0xFFFF'FFFFU);
    if (!key.empty()) {
      frame_state = ~foundation::crc32_ieee(
          reinterpret_cast<const std::uint8_t*>(key.data()), key.size(), frame_state);
    }
    std::uint32_t val_state = 0xFFFF'FFFFU;
    std::array<std::uint8_t, kIoChunkBytes> chunk{};
    std::uint32_t remaining = val_length;
    std::uint64_t pos = val_offset;
    while (remaining > 0U) {
      const std::size_t step = (remaining < kIoChunkBytes) ? remaining : kIoChunkBytes;
      const auto slice = std::span<std::uint8_t>{chunk.data(), step};
      const foundation::Status rd_st = read_exact_at(src_file, pos, slice);
      if (!rd_st.is_ok()) {
        return rd_st;
      }
      val_state = ~foundation::crc32_ieee(slice.data(), slice.size(), val_state);
      frame_state = ~foundation::crc32_ieee(slice.data(), slice.size(), frame_state);
      pos += step;
      remaining -= static_cast<std::uint32_t>(step);
    }
    out_value_crc32 = ~val_state;
    out_frame_crc32 = ~frame_state;
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Status stream_value_into_committer(
      const File& src_file, std::uint64_t val_offset, std::uint32_t val_length,
      std::uint32_t expected_crc32, AtomicFileCommitter& committer) noexcept {
    std::array<std::uint8_t, kIoChunkBytes> chunk{};
    std::uint32_t running_crc_state = 0xFFFF'FFFFU;
    std::uint32_t remaining = val_length;
    std::uint64_t pos = val_offset;
    while (remaining > 0U) {
      const std::size_t step = (remaining < kIoChunkBytes) ? remaining : kIoChunkBytes;
      const auto slice = std::span<std::uint8_t>{chunk.data(), step};
      const foundation::Status rd_st = read_exact_at(src_file, pos, slice);
      if (!rd_st.is_ok()) {
        return rd_st;
      }
      running_crc_state = ~foundation::crc32_ieee(slice.data(), slice.size(), running_crc_state);
      const foundation::Status wr_st = committer.write_chunk(slice);
      if (!wr_st.is_ok()) {
        return wr_st;
      }
      pos += step;
      remaining -= static_cast<std::uint32_t>(step);
    }
    if ((~running_crc_state) != expected_crc32) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }
    return foundation::Status::ok();
  }

  // Probe verifying whether `candidate_offset` begins a valid committed journal record (`"KVR1"`
  // magic + legal lengths + matching IEEE CRC-32).
  [[nodiscard]] bool is_valid_committed_record_at(
      std::uint64_t candidate_offset, std::uint64_t total_file_bytes) const noexcept {
    if (candidate_offset >= total_file_bytes ||
        (total_file_bytes - candidate_offset) < kRecordHeaderBytes) {
      return false;
    }
    std::array<std::uint8_t, kRecordHeaderBytes> hdr{};
    if (!read_exact_at(journal_file_, candidate_offset, hdr).is_ok()) {
      return false;
    }
    const std::uint32_t rmagic = foundation::read_little_endian_u32(hdr.data() + 0U);
    const std::uint8_t raw_op = hdr[4];
    const std::uint16_t key_len = foundation::read_little_endian_u16(hdr.data() + 6U);
    const std::uint32_t val_len = foundation::read_little_endian_u32(hdr.data() + 8U);
    const std::uint32_t expected_crc = foundation::read_little_endian_u32(hdr.data() + 20U);
    const std::uint64_t remaining = total_file_bytes - candidate_offset;
    const std::uint64_t frame_total =
        kRecordHeaderBytes + static_cast<std::uint64_t>(key_len) + val_len;
    if (rmagic != kRecordMagic || key_len == 0U || key_len > MaxKeyBytes ||
        val_len > MaxValueBytes || frame_total > remaining ||
        (raw_op != static_cast<std::uint8_t>(RecordOp::Put) &&
         raw_op != static_cast<std::uint8_t>(RecordOp::DeleteTombstone))) {
      return false;
    }

    std::array<char, MaxKeyBytes> key_buf{};
    const auto key_bytes =
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(key_buf.data()), key_len};
    if (!read_exact_at(journal_file_, candidate_offset + kRecordHeaderBytes, key_bytes).is_ok()) {
      return false;
    }
    std::uint32_t val_crc = 0U;
    std::uint32_t frame_crc = 0U;
    const foundation::Status crc_st = compute_disk_record_crc32(
        journal_file_, std::span<const std::uint8_t>{hdr.data(), 20U},
        std::string_view{key_buf.data(), key_len},
        candidate_offset + kRecordHeaderBytes + key_len, val_len, val_crc, frame_crc);
    return crc_st.is_ok() && (frame_crc == expected_crc);
  }

  // Scans `[scan_start, total_file_bytes)` in 256-byte stack windows to check whether ANY valid
  // committed record exists after a corrupt offset — preventing mid-file bit flips from being
  // misclassified as brownout torn tails and truncated!
  [[nodiscard]] bool has_subsequent_committed_record(
      std::uint64_t scan_start, std::uint64_t total_file_bytes) const noexcept {
    if (scan_start >= total_file_bytes ||
        (total_file_bytes - scan_start) < kRecordHeaderBytes) {
      return false;
    }
    std::array<std::uint8_t, kIoChunkBytes + 3U> window{};
    std::uint64_t pos = scan_start;
    while (pos + kRecordHeaderBytes <= total_file_bytes) {
      const std::uint64_t avail = total_file_bytes - pos;
      const std::size_t to_read =
          (avail < window.size()) ? static_cast<std::size_t>(avail) : window.size();
      if (to_read < 4U) {
        break;
      }
      if (!read_exact_at(journal_file_, pos,
                         std::span<std::uint8_t>{window.data(), to_read})
               .is_ok()) {
        return false;
      }
      const std::size_t limit = to_read - 3U;
      for (std::size_t idx = 0U; idx < limit; ++idx) {
        if (foundation::read_little_endian_u32(window.data() + idx) == kRecordMagic) {
          if (is_valid_committed_record_at(pos + idx, total_file_bytes)) {
            return true;
          }
        }
      }
      pos += limit;
    }
    return false;
  }

  [[nodiscard]] foundation::Status write_fresh_superblock() noexcept {
    std::array<std::uint8_t, kSuperblockBytes> sb{};
    encode_superblock(1U, sb);
    const foundation::Status st = journal_file_.write_all_at(0ULL, sb);
    if (!st.is_ok()) {
      return st;
    }
    const foundation::Status sync_st = journal_file_.sync_all();
    if (!sync_st.is_ok()) {
      return sync_st;
    }
    write_offset_ = kSuperblockBytes;
    generation_ = 1U;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status append_record_frame(
      RecordOp op, std::string_view key, std::span<const std::uint8_t> value,
      std::uint64_t sequence, std::uint64_t& out_value_offset) noexcept {
    std::array<std::uint8_t, kRecordHeaderBytes> hdr{};
    encode_record_header(op, key, value, sequence, hdr);

    const std::uint64_t frame_start = write_offset_;
    if (const foundation::Status st1 = journal_file_.write_all_at(frame_start, hdr); !st1.is_ok()) {
      return st1;
    }
    const auto key_span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(key.data()), key.size()};
    if (const foundation::Status st2 =
            journal_file_.write_all_at(frame_start + kRecordHeaderBytes, key_span);
        !st2.is_ok()) {
      return st2;
    }
    const std::uint64_t val_pos = frame_start + kRecordHeaderBytes + key.size();
    if (!value.empty()) {
      if (const foundation::Status st3 = journal_file_.write_all_at(val_pos, value); !st3.is_ok()) {
        return st3;
      }
    }
    if (options_.sync_on_every_mutation) {
      const foundation::Status sync_st = journal_file_.sync_data();
      if (!sync_st.is_ok()) {
        return sync_st;
      }
    }
    out_value_offset = val_pos;
    write_offset_ = val_pos + value.size();
    return foundation::Status::ok();
  }

  void erase_dense_index(std::size_t victim_idx) noexcept {
    const KeyType victim_key = entries_[victim_idx].key;
    (void)index_map_.erase(victim_key);
    const std::size_t last_idx = live_count_ - 1U;
    if (victim_idx != last_idx) {
      entries_[victim_idx] = entries_[last_idx];
      (void)index_map_.insert_or_assign(entries_[victim_idx].key, victim_idx);
    }
    entries_[last_idx] = LiveEntry{};
    --live_count_;
  }

  [[nodiscard]] foundation::Status replay_existing_journal(
      std::uint64_t total_file_bytes) noexcept {
    if (total_file_bytes < kSuperblockBytes) {
      return foundation::StatusCode::MalformedPayload;
    }

    std::array<std::uint8_t, kSuperblockBytes> sb{};
    const foundation::Status sb_rd = read_exact_at(journal_file_, 0ULL, sb);
    if (!sb_rd.is_ok()) {
      return sb_rd;
    }

    const std::uint32_t magic = foundation::read_little_endian_u32(sb.data() + 0U);
    const std::uint16_t version = foundation::read_little_endian_u16(sb.data() + 4U);
    const std::uint32_t gen = foundation::read_little_endian_u32(sb.data() + 12U);
    const std::uint32_t stored_sb_crc = foundation::read_little_endian_u32(sb.data() + 28U);
    if (magic != kSuperblockMagic || version != kFormatVersion) {
      return foundation::StatusCode::MalformedPayload;
    }
    if (foundation::crc32_ieee(sb.data(), 28U) != stored_sb_crc) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }
    generation_ = gen;

    std::uint64_t cursor = kSuperblockBytes;
    std::array<std::uint8_t, kRecordHeaderBytes> rec_hdr{};
    std::array<char, MaxKeyBytes> key_buf{};

    while (cursor < total_file_bytes) {
      const std::uint64_t remaining = total_file_bytes - cursor;
      if (remaining < kRecordHeaderBytes) {
        return handle_torn_tail(cursor, total_file_bytes);
      }
      const foundation::Status hdr_rd = read_exact_at(journal_file_, cursor, rec_hdr);
      if (!hdr_rd.is_ok()) {
        return hdr_rd;
      }

      const std::uint32_t rmagic = foundation::read_little_endian_u32(rec_hdr.data() + 0U);
      const std::uint8_t raw_op = rec_hdr[4];
      const std::uint16_t key_len = foundation::read_little_endian_u16(rec_hdr.data() + 6U);
      const std::uint32_t val_len = foundation::read_little_endian_u32(rec_hdr.data() + 8U);
      const std::uint64_t seq = foundation::read_little_endian_u64(rec_hdr.data() + 12U);
      const std::uint32_t expected_crc = foundation::read_little_endian_u32(rec_hdr.data() + 20U);

      const bool valid_header_shape =
          (rmagic == kRecordMagic) && (key_len > 0U && key_len <= MaxKeyBytes) &&
          (val_len <= MaxValueBytes) &&
          (raw_op == static_cast<std::uint8_t>(RecordOp::Put) ||
           raw_op == static_cast<std::uint8_t>(RecordOp::DeleteTombstone));

      if (!valid_header_shape) {
        // If another valid committed record exists after `cursor + 1`, this is mid-file
        // corruption and MUST NEVER be truncated!
        if (has_subsequent_committed_record(cursor + 1ULL, total_file_bytes)) {
          return foundation::StatusCode::IntegrityCheckFailed;
        }
        return handle_torn_tail(cursor, total_file_bytes);
      }

      const std::uint64_t frame_total =
          kRecordHeaderBytes + static_cast<std::uint64_t>(key_len) + val_len;
      if (frame_total > remaining) {
        // Partial final frame truncated at EOF by power loss -> genuine torn tail unless a valid
        // record somehow starts inside the remaining tail bytes.
        if (has_subsequent_committed_record(cursor + 1ULL, total_file_bytes)) {
          return foundation::StatusCode::IntegrityCheckFailed;
        }
        return handle_torn_tail(cursor, total_file_bytes);
      }

      const auto key_byte_span = std::span<std::uint8_t>{
          reinterpret_cast<std::uint8_t*>(key_buf.data()), key_len};
      const foundation::Status key_rd =
          read_exact_at(journal_file_, cursor + kRecordHeaderBytes, key_byte_span);
      if (!key_rd.is_ok()) {
        return key_rd;
      }

      const std::uint64_t val_disk_pos = cursor + kRecordHeaderBytes + key_len;
      const std::string_view key_sv{key_buf.data(), key_len};
      std::uint32_t vcrc = 0U;
      std::uint32_t computed_crc = 0U;
      const foundation::Status crc_rd = compute_disk_record_crc32(
          journal_file_, std::span<const std::uint8_t>{rec_hdr.data(), 20U}, key_sv, val_disk_pos,
          val_len, vcrc, computed_crc);
      if (!crc_rd.is_ok()) {
        return crc_rd;
      }

      if (computed_crc != expected_crc) {
        // If `cursor + frame_total < total_file_bytes` (non-terminal record!) or any valid
        // committed record exists after `cursor`, refuse truncation and report corruption!
        if ((cursor + frame_total) < total_file_bytes ||
            has_subsequent_committed_record(cursor + 1ULL, total_file_bytes)) {
          return foundation::StatusCode::IntegrityCheckFailed;
        }
        return handle_torn_tail(cursor, total_file_bytes);
      }

      KeyType parsed_key{};
      if (!make_lookup_key(key_sv, parsed_key)) {
        return foundation::StatusCode::MalformedPayload;
      }

      if (raw_op == static_cast<std::uint8_t>(RecordOp::Put)) {
        if (const std::size_t* existing = index_map_.find(parsed_key); existing != nullptr) {
          entries_[*existing].value_offset = val_disk_pos;
          entries_[*existing].value_length = val_len;
          entries_[*existing].value_crc32 = vcrc;
          entries_[*existing].sequence = seq;
          ++dead_records_;
        } else {
          if (live_count_ >= MaxLiveKeys) {
            return foundation::StatusCode::QuotaExceeded;
          }
          const std::size_t slot = live_count_++;
          entries_[slot] = LiveEntry{parsed_key, val_disk_pos, val_len, vcrc, seq};
          (void)index_map_.insert_or_assign(parsed_key, slot);
        }
      } else {
        if (const std::size_t* existing = index_map_.find(parsed_key); existing != nullptr) {
          erase_dense_index(*existing);
          dead_records_ += 2U;
        } else {
          ++dead_records_;
        }
      }

      if (seq >= next_sequence_) {
        next_sequence_ = seq + 1ULL;
      }
      cursor += frame_total;
    }

    write_offset_ = cursor;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status handle_torn_tail(
      std::uint64_t valid_end_offset, std::uint64_t original_size) noexcept {
    if (!options_.auto_truncate_torn_tail) {
      return foundation::StatusCode::IntegrityCheckFailed;
    }
    const foundation::Status trunc_st = journal_file_.truncate(valid_end_offset);
    if (!trunc_st.is_ok()) {
      return trunc_st;
    }
    const foundation::Status sync_st = journal_file_.sync_all();
    if (!sync_st.is_ok()) {
      return sync_st;
    }
    recovered_tail_bytes_ = original_size - valid_end_offset;
    write_offset_ = valid_end_offset;
    return foundation::Status::ok();
  }

  File journal_file_{};
  ScopedFileLock exclusive_lock_{};
  Path path_{};
  JournalStoreOptions options_{};
  foundation::FixedHashMap<KeyType, std::size_t, kHashSlotCapacity, KeyHasher> index_map_{};
  std::array<LiveEntry, MaxLiveKeys> entries_{};
  std::size_t live_count_{0U};
  std::uint64_t next_sequence_{1ULL};
  std::uint64_t write_offset_{0ULL};
  std::uint32_t dead_records_{0U};
  std::uint64_t recovered_tail_bytes_{0ULL};
  std::uint32_t generation_{1U};
  foundation::Status last_compaction_status_{foundation::Status::ok()};
};

}  // namespace gbx::api::storage
