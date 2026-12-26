/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestFoundationCore.cpp
 *
 * Unit tests for Foundation Expected, Status, spans, formatting, and strings.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string_view>

#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/FixedHashMap.hpp"
#include "gbx/Foundation/FixedVector.hpp"
#include "gbx/Foundation/IntrusiveList.hpp"
#include "gbx/Foundation/IntrusiveRedBlackTree.hpp"
#include "gbx/Foundation/LockFreeRingBuffer.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace {

int g_failures = 0;

void check_true(bool cond, const char* expr, int line) noexcept {
  if (!cond) {
    std::fprintf(stderr, "FAIL TestFoundationCore:%d: %s\n", line, expr);
    ++g_failures;
  }
}

#define CHECK(expr) check_true(static_cast<bool>(expr), #expr, __LINE__)

struct TestListTag {};
struct ListEntry : public gbx::foundation::IntrusiveListNode<TestListTag> {
  int value{0};
};

struct TestTreeTag {};
struct TreeEntry : public gbx::foundation::IntrusiveRedBlackNode<TestTreeTag> {
  std::uint32_t key{0U};
  int payload{0};
};

struct TreeKeyExtractor {
  static constexpr const std::uint32_t& key(const TreeEntry& item) noexcept { return item.key; }
};

void test_status_expected() noexcept {
  using namespace gbx::foundation;
  const Status ok = Status::ok();
  CHECK(ok.is_ok());
  CHECK(ok.code() == StatusCode::Ok);

  const Status err{StatusCode::QuotaExceeded};
  CHECK(!err.is_ok());
  CHECK(err.code() == StatusCode::QuotaExceeded);

  Expected<int> good{42};
  CHECK(good.has_value());
  CHECK(good.value() == 42);

  Expected<int> bad = unexpected(Status{StatusCode::NotFound});
  CHECK(!bad.has_value());
  CHECK(bad.error().code() == StatusCode::NotFound);
}

void test_static_string() noexcept {
  using namespace gbx::foundation;
  StaticString<31U> str{};
  CHECK(str.empty());
  CHECK(str.assign("Gearbox6"));
  CHECK(str.append(" OS"));
  CHECK(str.view() == "Gearbox6 OS");
  CHECK(str.append_char('!'));
  CHECK(str.view() == "Gearbox6 OS!");
  CHECK(str.size() == 12U);

  // Truncation boundary guard: string exceeding capacity must stay null-terminated & bounded.
  StaticString<7U> tiny{};
  CHECK(!tiny.assign("0123456789"));
  CHECK(tiny.size() <= 7U);
}

void test_fixed_vector() noexcept {
  using namespace gbx::foundation;
  FixedVector<int, 4U> vec{};
  CHECK(vec.empty());
  CHECK(vec.push_back(10));
  CHECK(vec.push_back(20));
  CHECK(vec.emplace_back(30));
  CHECK(vec.push_back(40));
  CHECK(vec.full());
  CHECK(!vec.push_back(50));
  CHECK(vec.size() == 4U);
  CHECK(vec[0] == 10 && vec[3] == 40);
  vec.pop_back();
  CHECK(vec.size() == 3U);
  vec.clear();
  CHECK(vec.empty());
}

void test_fixed_hash_map() noexcept {
  using namespace gbx::foundation;
  FixedHashMap<std::uint32_t, int, 16U> map{};
  CHECK(map.empty());
  for (std::uint32_t i = 1U; i <= 10U; ++i) {
    CHECK(map.insert_or_assign(i * 100U, static_cast<int>(i * 7U)));
  }
  CHECK(map.size() == 10U);
  CHECK(map.find(500U) != nullptr && *map.find(500U) == 35);
  CHECK(map.insert_or_assign(500U, 999));
  CHECK(map.size() == 10U);
  CHECK(map.find(500U) != nullptr && *map.find(500U) == 999);
  CHECK(map.erase(500U));
  CHECK(map.find(500U) == nullptr);
  CHECK(map.size() == 9U);
  CHECK(map.insert_or_assign(500U, 123));
  CHECK(map.find(500U) != nullptr && *map.find(500U) == 123);
}

void test_intrusive_list() noexcept {
  using namespace gbx::foundation;
  std::array<ListEntry, 3U> items{};
  items[0].value = 1;
  items[1].value = 2;
  items[2].value = 3;

  IntrusiveList<ListEntry, TestListTag> list{};
  CHECK(list.empty());
  list.push_back(items[0]);
  list.push_back(items[1]);
  list.push_front(items[2]);  // order: 3, 1, 2
  CHECK(list.size() == 3U);

  ListEntry* first = list.pop_front();
  CHECK(first != nullptr && first->value == 3);
  list.remove(items[1]);
  CHECK(list.size() == 1U);
  ListEntry* last = list.pop_front();
  CHECK(last != nullptr && last->value == 1);
  CHECK(list.empty());
}

void test_intrusive_rb_tree() noexcept {
  using namespace gbx::foundation;
  std::array<TreeEntry, 8U> nodes{};
  const std::array<std::uint32_t, 8U> keys{50U, 20U, 70U, 10U, 30U, 60U, 80U, 25U};
  IntrusiveRedBlackTree<TreeEntry, TreeKeyExtractor, TestTreeTag> tree{};

  for (std::size_t i = 0U; i < nodes.size(); ++i) {
    nodes[i].key = keys[i];
    nodes[i].payload = static_cast<int>(i);
    CHECK(tree.insert(nodes[i]));
  }
  CHECK(tree.size() == 8U);
  CHECK(!tree.insert(nodes[0]));  // duplicate key rejected

  TreeEntry* found = tree.find(30U);
  CHECK(found != nullptr && found->key == 30U);
  TreeEntry* lb = tree.lower_bound(26U);
  CHECK(lb != nullptr && lb->key == 30U);

  // Verify strict ascending in-order traversal.
  std::uint32_t prev = 0U;
  std::size_t visited = 0U;
  for (TreeEntry* cur = tree.first(); cur != nullptr; cur = tree.next(cur)) {
    CHECK(cur->key > prev);
    prev = cur->key;
    ++visited;
  }
  CHECK(visited == 8U);

  tree.remove(nodes[1]);  // remove 20
  tree.remove(nodes[0]);  // remove 50
  CHECK(tree.size() == 6U);
  CHECK(tree.find(20U) == nullptr);
  CHECK(tree.find(50U) == nullptr);
}

void test_lock_free_ring_buffer() noexcept {
  using namespace gbx::foundation;
  LockFreeRingBuffer<std::uint16_t, 8U> ring{};
  CHECK(ring.empty());
  CHECK(ring.available_to_write() == 8U);

  for (std::uint16_t i = 0U; i < 8U; ++i) {
    CHECK(ring.try_push(static_cast<std::uint16_t>(100U + i)));
  }
  CHECK(ring.full());
  CHECK(!ring.try_push(999U));

  std::uint16_t out = 0U;
  for (std::uint16_t i = 0U; i < 4U; ++i) {
    CHECK(ring.try_pop(out));
    CHECK(out == static_cast<std::uint16_t>(100U + i));
  }

  // Exercise bulk zero-copy write/read spans across wrap-around.
  auto wsp = ring.acquire_write_span();
  CHECK(!wsp.empty());
  wsp[0] = 777U;
  ring.commit_write(1U);
  CHECK(ring.available_to_read() == 5U);

  auto rsp = ring.acquire_read_span();
  CHECK(rsp.size() == 4U && rsp[0] == 104U);
  ring.commit_read(4U);
  CHECK(ring.try_pop(out) && out == 777U);
  CHECK(ring.empty());
}

void test_checked_math() noexcept {
  using namespace gbx::foundation;
  const auto ok_add = checked_add<std::uint32_t>(100U, 250U);
  CHECK(ok_add.has_value() && ok_add.value() == 350U);
  CHECK(!checked_add<std::uint32_t>(std::numeric_limits<std::uint32_t>::max(), 1U).has_value());

  const auto ok_sub = checked_sub<std::uint32_t>(50U, 20U);
  CHECK(ok_sub.has_value() && ok_sub.value() == 30U);
  CHECK(!checked_sub<std::uint32_t>(10U, 20U).has_value());

  const auto ok_mul = checked_mul<std::uint32_t>(1024U, 64U);
  CHECK(ok_mul.has_value() && ok_mul.value() == 65'536U);
  CHECK(!checked_mul<std::uint32_t>(std::numeric_limits<std::uint32_t>::max(), 2U).has_value());

  const auto aligned = checked_align_up(65'537U, 65'536U);
  CHECK(aligned.has_value() && aligned.value() == 131'072U);
  CHECK(!checked_align_up(100U, 3U).has_value());
  CHECK(range_within_bounds(64U, 128U, 256U));
  CHECK(!range_within_bounds(200U, 100U, 256U));
}

void test_utf8_cyrillic() noexcept {
  using namespace gbx::foundation::utf8;
  const std::string_view text = "Привет, Gearbox6! Ёжик";
  CHECK(count_codepoints(text) == 22U);

  // Decode first Cyrillic codepoint 'П' (U+041F) and verify round-trip encode.
  const DecodedCodepoint first = decode_one(text);
  CHECK(first.valid && first.codepoint == U'\u041F' && first.byte_length == 2U);

  char enc_buf[4]{};
  const std::uint8_t enc_len = encode_one(U'\u0401', enc_buf);  // 'Ё'
  CHECK(enc_len == 2U);
  const DecodedCodepoint dec_yo = decode_one(std::string_view{enc_buf, enc_len});
  CHECK(dec_yo.valid && dec_yo.codepoint == U'\u0401');

  // safe_prefix_length must never bisect a multi-byte Cyrillic UTF-8 character.
  const std::size_t safe = safe_prefix_length("Ёжик", 3U);
  CHECK(safe == 2U);
}

void test_path_view() noexcept {
  using namespace gbx::foundation;
  const PathView p{"/sd/apps/mesh/manifest.json"};
  CHECK(p.is_absolute());
  CHECK(!p.is_root());
  CHECK(!p.has_invalid_characters());
  CHECK(!p.has_parent_traversal());

  std::array<std::string_view, 4U> segs{};
  std::size_t n = 0U;
  for (auto it = p.begin(); it != p.end() && n < segs.size(); ++it) {
    segs[n++] = *it;
  }
  CHECK(n == 4U);
  CHECK(segs[0] == "sd" && segs[1] == "apps" && segs[2] == "mesh" && segs[3] == "manifest.json");

  const PathView bad{"/sd/apps/../vault/secret.kdbx"};
  CHECK(bad.has_parent_traversal());
  CHECK(PathView{"/sd\\bad"}.has_invalid_characters());
}

}  // namespace

int main() {
  test_status_expected();
  test_static_string();
  test_fixed_vector();
  test_fixed_hash_map();
  test_intrusive_list();
  test_intrusive_rb_tree();
  test_lock_free_ring_buffer();
  test_checked_math();
  test_utf8_cyrillic();
  test_path_view();

  if (g_failures != 0) {
    std::fprintf(stderr, "TestFoundationCore: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("TestFoundationCore: PASS\n");
  return 0;
}
