/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestApiLayers.cpp
 *
 * Unit tests verifying Api/ layering, geometry, graphics, and UI contracts.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

// Layer 2 — Api/*
#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/DirtyRegionBatch.hpp"
#include "gbx/Api/Graphics/Painter.hpp"
#include "gbx/Api/Graphics/Surface.hpp"
#include "gbx/Api/Graphics/TextShaper.hpp"
#include "gbx/Api/Input/InputMethodEngine.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/Ipc/Channel.hpp"
#include "gbx/Api/Ipc/MessageReader.hpp"
#include "gbx/Api/Ipc/MessageWriter.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/System/Event.hpp"
#include "gbx/Api/System/SystemRuntimeHooks.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/NodeIdentity.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/Navigation/MapProjection.hpp"
#include "gbx/Api/Networking/HttpRequest.hpp"
#include "gbx/Api/Networking/Ipv4Address.hpp"
#include "gbx/Api/Networking/Ipv6Address.hpp"
#include "gbx/Api/Networking/NtpClient.hpp"
#include "gbx/Api/Networking/SocketEndpoint.hpp"
#include "gbx/Api/Networking/WebSocketStream.hpp"
#include "gbx/Api/Security/SecureBuffer.hpp"
#include "gbx/Api/Security/TotpGenerator.hpp"
#include "gbx/Api/System/EventLoop.hpp"
#include "gbx/Api/System/TimeZone.hpp"
#include "gbx/Api/UserInterface/FocusNavigator.hpp"
#include "gbx/Api/UserInterface/ListView.hpp"
#include "gbx/Api/UserInterface/ModalDialog.hpp"
#include "gbx/Api/UserInterface/ThemeTokens.hpp"
#include "gbx/Api/UserInterface/Window.hpp"

// Layer 3 — All 14 Environment/* service headers (multi-header linkability verification)
#include "gbx/Environment/AudioMixerService/AudioMixerService.hpp"
#include "gbx/Environment/CompanionSyncService/CompanionSyncService.hpp"
#include "gbx/Environment/DisplayCompositor/DisplayCompositorService.hpp"
#include "gbx/Environment/InitSupervisor/InitSupervisor.hpp"
#include "gbx/Environment/InputMethodService/InputMethodService.hpp"
#include "gbx/Environment/MeshRadioService/MeshRadioService.hpp"
#include "gbx/Environment/NavigationService/NavigationService.hpp"
#include "gbx/Environment/NetworkManager/NetworkManagerService.hpp"
#include "gbx/Environment/NotificationCenterService/NotificationCenterService.hpp"
#include "gbx/Environment/PackageRegistryService/PackageRegistryService.hpp"
#include "gbx/Environment/PowerProfileService/PowerProfileService.hpp"
#include "gbx/Environment/SecurityVaultService/SecurityVaultService.hpp"
#include "gbx/Environment/SettingsBrokerService/SettingsBrokerService.hpp"
#include "gbx/Environment/StorageMountService/StorageMountService.hpp"

// Layer 4 — All 4 Applications/* headers (multi-header linkability verification)
#include "gbx/Applications/Launcher/LauncherApplication.hpp"
#include "gbx/Applications/MeshCommunicator/MeshCommunicatorApplication.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramCommunicatorApplication.hpp"
#include "gbx/Applications/Terminal/TerminalApplication.hpp"

namespace {

int g_failures = 0;

void check_true(bool cond, const char* expr, int line) noexcept {
  if (!cond) {
    std::fprintf(stderr, "FAIL TestApiLayers:%d: %s\n", line, expr);
    ++g_failures;
  }
}

#define CHECK(expr) check_true(static_cast<bool>(expr), #expr, __LINE__)

void test_api_system() noexcept {
  using namespace gbx::api::system;
  const auto parsed = CivilDateTime::parse_iso8601("2026-12-20T14:30:05+03:00");
  CHECK(parsed.has_value());
  CHECK(parsed.value().local_datetime.year == 2026);
  CHECK(parsed.value().offset.total_offset_seconds() == 10'800);
  const auto formatted = parsed.value().local_datetime.format_iso8601(parsed.value().offset);
  CHECK(formatted.view() == "2026-12-20T14:30:05+03:00");

  gbx::coroutines::CoroutineFramePool<128U, 8U, 256U, 8U, 512U, 4U> pool{};
  EventLoop loop{pool};
  bool timer_fired = false;
  const auto timer_id =
      loop.schedule_at(gbx::foundation::Deadline::immediate(), [&timer_fired]() noexcept {
        timer_fired = true;
      });
  CHECK(timer_id.has_value());
  const auto work = loop.run_until_idle();
  CHECK(work.has_value() && work.value() >= 1U);
  CHECK(timer_fired);
}

void test_api_ipc() noexcept {
  using namespace gbx::api::ipc;
  InlineMessageWriter<256U> writer{};
  CHECK(writer.write_u32(0x12345678U).is_ok());
  CHECK(writer.write_string("Привет, Gearbox6!").is_ok());
  CHECK(writer.write_tlv_u16(7U, 4096U).is_ok());

  const MessageHeader tmpl = MessageHeader::make_request(
      ProtocolId{0x1001U}, 11U, TransactionId{42U});
  const auto hdr = writer.finalize_header(tmpl, true);
  CHECK(hdr.has_value());

  MessageReader reader{writer.written_span()};
  CHECK(reader.verify_payload_integrity(hdr.value(), true).is_ok());
  const auto v32 = reader.read_u32();
  const auto txt = reader.read_string();
  const auto tlv = reader.read_tlv();
  CHECK(v32.has_value() && v32.value() == 0x12345678U);
  CHECK(txt.has_value() && txt.value() == "Привет, Gearbox6!");
  CHECK(tlv.has_value() && tlv.value().tag == 7U);
  const auto tlv_u16 = tlv.value().as_u16();
  CHECK(tlv_u16.has_value() && tlv_u16.value() == 4096U);
}

void test_api_graphics_ui() noexcept {
  using namespace gbx::api::graphics;
  using namespace gbx::api::user_interface;

  const ColorRgb565 amber = colors::kNightPendingAmber;
  CHECK(amber.raw() != 0U);
  CHECK(colors::kNightTextPrimary.has_readable_contrast_against(colors::kNightBackground));

  DirtyRegionBatch dirty{Rectangle::full_tdeck_screen()};
  dirty.mark_dirty(Rectangle{0, 0, 100U, 20U});
  dirty.mark_dirty(Rectangle{80, 0, 100U, 20U});
  CHECK(!dirty.empty());

  const BitmapFont font = BitmapFont::builtin_fallback_mono();
  std::array<TextLineSpan, 4U> lines{};
  const TextMeasurement wrapped = TextShaper::wrap_lines(
      font, "Gearbox6 Связь работает без интернета", 140U, lines);
  CHECK(wrapped.line_count >= 2U);

  auto surf_res = Surface::allocate_shared(
      SurfaceId{7U}, SurfaceConfig{}.with_bounds(Rectangle::full_tdeck_screen()));
  CHECK(surf_res.has_value());
  Surface surface = std::move(surf_res).value();

  static constexpr std::array<std::string_view, 3U> kRows{"MeshCore", "Meshtastic", "Terminal"};
  auto model = SpanVirtualListModel<
      std::string_view, void (*)(std::size_t, const std::string_view&, VirtualListRow&)>{
      std::span<const std::string_view>{kRows.data(), kRows.size()},
      [](std::size_t, const std::string_view& label, VirtualListRow& out) {
        (void)out.title.assign(label);
      }};

  Window win{ThemeTokens::night_obsidian_amber()};
  win.attach_surface(&surface);
  win.set_title("Inbox", "3");
  ListView list{WidgetId{10U}, &model};
  win.set_content_root(&list);
  CHECK(win.focus_navigator().register_widget(&list));
  CHECK(win.render_damaged());
  CHECK(win.focus_navigator().focused_widget() == &list);

  // ModalDialog traps focus while open and restores previous focus on Escape.
  win.modal_dialog().configure_destructive_confirmation(
      "Удалить чат?", "История будет стерта", ShortcutActionId{1U}, ShortcutActionId{2U});
  win.open_modal_dialog(0U);
  CHECK(win.modal_dialog().is_open());
  CHECK(win.focus_navigator().is_modal_trapped());
  CHECK(win.render_damaged());

  const auto esc = gbx::api::input::KeyboardEvent::make(
      gbx::api::input::PhysicalKeyCode::Escape, gbx::api::input::KeyAction::Press);
  CHECK(win.handle_key_event(esc) == EventOutcome::HandledNeedsRepaint);
  CHECK(!win.modal_dialog().is_open());
  CHECK(!win.focus_navigator().is_modal_trapped());
  CHECK(win.focus_navigator().focused_widget() == &list);
}

void test_api_input() noexcept {
  using namespace gbx::api::input;
  InputMethodEngine ime{KeyboardLayoutId::EnglishQwerty, KeyboardLayoutId::RussianJcuken};
  const auto t0 = gbx::foundation::MonotonicTime{1'000'000ULL};
  const auto t1 = gbx::foundation::MonotonicTime{25'000'000ULL};

  // Wake-from-sleep event must never type or latch sticky modifiers.
  const auto wake = ime.process_physical_key(PhysicalKeyCode::A, KeyAction::Press, t0, true);
  CHECK(wake.event.has_value() && wake.event.value().woke_from_sleep &&
        wake.event.value().translated_codepoint_utf32 == 0U);

  // Sym + Space switches EN <-> RU cleanly.
  (void)ime.process_physical_key(PhysicalKeyCode::Sym, KeyAction::Press, t1);
  const auto sw = ime.process_physical_key(PhysicalKeyCode::Space, KeyAction::Press, t1);
  (void)ime.process_physical_key(PhysicalKeyCode::Space, KeyAction::Release, t1);
  (void)ime.process_physical_key(PhysicalKeyCode::Sym, KeyAction::Release, t1);
  CHECK(sw.layout_switched && ime.active_layout() == KeyboardLayoutId::RussianJcuken);

  // TapSlopTracker accepts <= 7px drift and cancels > 7px drift.
  TapSlopTracker slop{};
  const gbx::api::graphics::Rectangle region{0, 0, 120U, 40U};
  CHECK(!slop.feed(TouchEvent::single(0U, TouchPhase::Began, {20, 20}), region).has_value());
  CHECK(!slop.feed(TouchEvent::single(0U, TouchPhase::Moved, {24, 23}), region).has_value());
  const auto tap = slop.feed(TouchEvent::single(0U, TouchPhase::Ended, {24, 23}), region);
  const gbx::api::graphics::Point expected_tap{24, 23};
  CHECK(tap.has_value() && tap.value() == expected_tap);

  CHECK(!slop.feed(TouchEvent::single(0U, TouchPhase::Began, {20, 20}), region).has_value());
  CHECK(!slop.feed(TouchEvent::single(0U, TouchPhase::Moved, {35, 20}), region).has_value());
  CHECK(!slop.feed(TouchEvent::single(0U, TouchPhase::Ended, {21, 20}), region).has_value());
}

void test_api_mesh_radio() noexcept {
  using namespace gbx::api::mesh_radio;
  const auto lf = modulation_for_preset(ModemPresetKind::LongFast);
  const auto sf = modulation_for_preset(ModemPresetKind::ShortFast);
  CHECK(calculate_packet_airtime_milliseconds(sf, 40U) <
        calculate_packet_airtime_milliseconds(lf, 40U));

  const auto eu = regulatory_band_for(RadioRegionCode::Eu868);
  const auto ru = regulatory_band_for(RadioRegionCode::Ru868);
  CHECK(eu.is_configured() && eu.max_hourly_airtime_ms() == 360'000U);
  CHECK(ru.is_configured() && ru.clamp_sx1262_tx_power_dbm(22) == 20);

  // NodeIdentity TOFU conflict alert protects against silent key spoofing.
  std::array<std::uint8_t, kX25519PublicKeyBytes> pk1{};
  std::array<std::uint8_t, kX25519PublicKeyBytes> pk2{};
  pk1[0] = 0x42U;
  pk2[0] = 0x99U;
  auto node_res = NodeIdentity::from_node_number_with_x25519(0x11223344U, pk1);
  CHECK(node_res.has_value() && node_res.value().trust_state() == KeyTrustState::TrustOnFirstUse);
  const KeyTrustState after = node_res.value().observe_x25519_public_key(pk2);
  CHECK(after == KeyTrustState::KeyConflictAlert);
  CHECK(node_res.value().x25519_encryption_public_key()[0] == 0x42U);
}

void test_api_navigation() noexcept {
  using namespace gbx::api::navigation;
  const auto moscow = GeoCoordinate::parse_geo_uri("geo:55.755800,37.617300,156.2");
  const auto spb = GeoCoordinate::parse_geo_uri("geo:59.934280,30.335099");
  CHECK(moscow.has_value() && spb.has_value());
  CHECK(moscow.value().has_altitude && moscow.value().altitude_mm == 156'200);
  const std::uint64_t dist_m = moscow.value().distance_meters_to(spb.value());
  CHECK(dist_m >= 633'000ULL && dist_m <= 636'000ULL);
  CHECK(moscow.value().format_geo_uri(false).view() == "geo:55.755800,37.617300");

  for (std::uint8_t z = 0U; z <= 16U; ++z) {
    const GlobalMapPixel px = WebMercatorProjection::geo_to_global_pixel(moscow.value(), z);
    CHECK(px.zoom == z);
    CHECK(px.pixel_x < GlobalMapPixel::world_size_pixels(z));
    CHECK(px.pixel_y < GlobalMapPixel::world_size_pixels(z));
  }
}

void test_api_networking() noexcept {
  using namespace gbx::api::networking;
  const auto v4 = Ipv4Address::parse("192.168.10.25");
  CHECK(v4.has_value() && v4.value().is_private());
  CHECK(v4.value().format().view() == "192.168.10.25");

  const auto v6 = Ipv6Address::parse("2001:0db8:0000:0000::1");
  CHECK(v6.has_value() && v6.value().format().view() == "2001:db8::1");

  const auto scoped = SocketEndpoint::parse("[fe80::1%4]:8443");
  CHECK(scoped.has_value() && scoped.value().scope_id() == 4U && scoped.value().port() == 8443U);

  auto req = HttpRequest::post("https://bridge.example.org:8443/gbx/v1/sync")
                 .bearer_auth("tok_test_123")
                 .body_text("{\"ok\":true}");
  CHECK(req.validate().is_ok());
  CHECK(req.parsed_url().port == 8443U && req.parsed_url().uses_tls());

  // WebSocketWireCodec round-trip header encode/decode + mask XOR.
  std::array<std::uint8_t, 14U> ws_hdr{};
  std::size_t ws_len = 0U;
  const std::array<std::uint8_t, 4U> mask{0x37U, 0xFAU, 0x21U, 0x3DU};
  CHECK(WebSocketWireCodec::encode_client_frame_header(WebSocketOpcode::Binary, true, 16ULL, mask,
                                                       ws_hdr, ws_len)
            .is_ok());
  WebSocketDecodedHeader decoded{};
  CHECK(WebSocketWireCodec::decode_frame_header(
            std::span<const std::uint8_t>{ws_hdr.data(), ws_len}, decoded, true)
            .is_ok());
  CHECK(decoded.opcode == WebSocketOpcode::Binary && decoded.payload_length == 16ULL);

  // NtpWireCodec request encoding & response decoding.
  const NtpTimestamp64 cookie{0xA1B2C3D4U, 0x01020304U};
  std::array<std::uint8_t, NtpWireCodec::kPacketBytes> ntp_req{};
  CHECK(NtpWireCodec::encode_client_request(cookie, ntp_req).is_ok());
  CHECK(ntp_req[0] == 0x23U);
}

void test_api_security() noexcept {
  using namespace gbx::api::security;
  auto sec_a = SecureBuffer<32U>::from_text("Gearbox6SecretKey!");
  auto sec_b = SecureBuffer<32U>::from_text("Gearbox6SecretKey!");
  auto sec_c = SecureBuffer<32U>::from_text("Gearbox6SecretKey?");
  CHECK(sec_a.has_value() && sec_b.has_value() && sec_c.has_value());
  CHECK(sec_a.value().constant_time_equals(sec_b.value()));
  CHECK(!sec_a.value().constant_time_equals(sec_c.value()));
  sec_a.value().zeroize();
  CHECK(sec_a.value().empty() && sec_a.value().is_all_zero());

  // RFC 4226 / RFC 6238 dynamic truncation + otpauth:// URI parsing.
  const std::array<std::uint8_t, 20U> kRfc4226Vector{
      0x1FU, 0x86U, 0x98U, 0x69U, 0x0EU, 0x02U, 0xCAU, 0x16U, 0x61U, 0x85U,
      0x50U, 0xEFU, 0x7FU, 0x19U, 0xDAU, 0x8EU, 0x94U, 0x5BU, 0x55U, 0x5AU};
  const auto trunc = TotpGenerator::dynamic_truncate(kRfc4226Vector, 6U);
  CHECK(trunc.has_value() && trunc.value() == 872921U);

  const auto otp = TotpGenerator::parse_otpauth_uri(
      "otpauth://totp/Gearbox6:alice%40example.com?secret=JBSWY3DPEHPK3PXP&digits=6&period=30");
  CHECK(otp.has_value() && otp.value().configuration.issuer.view() == "Gearbox6");
  CHECK(otp.value().configuration.account_name.view() == "alice@example.com");
  CHECK(otp.value().decoded_secret.size() == 10U);
}

struct MockWorld1Kernel
{
    std::uint32_t nextHandle{10U}, eventSignals{0U}, closedCount{0U}, clockCalls{0U};
    std::array<std::uint8_t, 64> ipcBuf{}, fileBuf{};
    std::size_t ipcLen{0U}, fileLen{0U};
    gbx::api::ipc::MessageHeader ipcHdr{};
};

std::int32_t MockWorld1Dispatch(void* ctx, const gbx::api::system::SystemCallFrame* f,
                                std::uintptr_t* o0, std::uintptr_t* o1) noexcept
{
    using namespace gbx::api::system;
    using namespace gbx::api::ipc;
    auto* k = static_cast<MockWorld1Kernel*>(ctx);
    const auto copy = [](std::uint8_t* d, const std::uint8_t* s, std::size_t n) noexcept {
        for (std::size_t i = 0U; i < n; ++i) { d[i] = s[i]; }
    };
    switch (f->syscallNumber)
    {
    case syscall_op::kHandleClose: ++k->closedCount; return 0;
    case syscall_op::kClockRead:
        ++k->clockCalls; *o0 = Lo32(123'456'789ULL); *o1 = Hi32(123'456'789ULL); return 0;
    case syscall_op::kEventCreate:
        *o0 = k->nextHandle++;
        k->eventSignals = f->arg1 ? static_cast<std::uint32_t>(WaitSignal::Readable) : 0U;
        return 0;
    case syscall_op::kObjectSignal:
        if (f->flags == 0U) { k->eventSignals = (k->eventSignals & ~static_cast<std::uint32_t>(f->arg1)) | static_cast<std::uint32_t>(f->arg2); }
        else if (f->flags == 1U && o0 != nullptr) { *o0 = k->eventSignals; }
        return 0;
    case syscall_op::kChannelCreatePair: *o0 = k->nextHandle++; *o1 = k->nextHandle++; return 0;
    case syscall_op::kChannelSendAsync:
        k->ipcHdr = *reinterpret_cast<const MessageHeader*>(f->arg1);
        k->ipcLen = (f->arg3 < k->ipcBuf.size()) ? f->arg3 : k->ipcBuf.size();
        copy(k->ipcBuf.data(), reinterpret_cast<const std::uint8_t*>(f->arg2), k->ipcLen);
        return 0;
    case syscall_op::kChannelReceive:
    {
        auto* pkt = reinterpret_cast<ReceivedChannelPacket*>(f->arg1);
        const std::size_t n = (k->ipcLen < f->arg3) ? k->ipcLen : f->arg3;
        pkt->header = k->ipcHdr;
        pkt->actual_payload_bytes = pkt->copied_payload_bytes = static_cast<std::uint32_t>(n);
        copy(reinterpret_cast<std::uint8_t*>(f->arg2), k->ipcBuf.data(), n);
        return 0;
    }
    case syscall_op::kVfsOpen: *o0 = k->nextHandle++; return 0;
    case syscall_op::kVfsWritev:
        k->fileLen = (f->arg2 < k->fileBuf.size()) ? f->arg2 : k->fileBuf.size();
        copy(k->fileBuf.data(), reinterpret_cast<const std::uint8_t*>(f->arg1), k->fileLen);
        *o0 = k->fileLen;
        return 0;
    case syscall_op::kVfsReadv:
    {
        const std::size_t n = (k->fileLen < f->arg2) ? k->fileLen : f->arg2;
        copy(reinterpret_cast<std::uint8_t*>(f->arg1), k->fileBuf.data(), n);
        *o0 = n;
        return 0;
    }
    default: return static_cast<std::int32_t>(gbx::foundation::StatusCode::NotSupported);
    }
}

void test_world1_runtime_hooks() noexcept
{
    using namespace gbx::api::system;
    using namespace gbx::api::ipc;
    using namespace gbx::api::storage;
    MockWorld1Kernel kernel{};
    const SystemRuntimeHooks hooks{&kernel, &MockWorld1Dispatch};
    {
        const ScopedSystemRuntimeHooks scoped{&hooks};
        std::uintptr_t tLo = 0U, tHi = 0U;
        CHECK(DispatchSystemCall(SystemCallFrame{syscall_op::kClockRead, 0U, 0U}, &tLo, &tHi).is_ok());
        CHECK(JoinU64(tLo, tHi) == 123'456'789ULL && kernel.clockCalls == 1U);
        CHECK(SystemClock::now_monotonic().nanoseconds() > 0ULL);
        auto ev = Event::create(EventResetMode::ManualReset, false);
        CHECK(ev.has_value() && ev.value().signal().is_ok());
        CHECK(ev.value().is_signaled().value() && ev.value().wait().is_ok());
        auto pair = Channel::create_pair();
        const std::array<std::uint8_t, 4> tx{'G', 'B', 'X', '6'};
        std::array<std::uint8_t, 4> rx{};
        const auto hdr = MessageHeader::make_request(ProtocolId{0x10U}, 4U, TransactionId{9U});
        CHECK(pair.has_value() && pair.value().first.send(hdr, tx).is_ok());
        const auto got = pair.value().second.receive(rx);
        CHECK(got.has_value() && got.value().copied_payload_bytes == 4U && rx == tx);
        auto file = File::open("/sd/test.bin", OpenOptions::read_write_create());
        CHECK(file.has_value() && file.value().write(tx).value() == 4U);
        CHECK(file.value().read(rx).value() == 4U && rx == tx);
    }
    CHECK(Event::create().error().code() == gbx::foundation::StatusCode::NotSupported);
}

}  // namespace

int main() {
  test_api_system();
  test_api_ipc();
  test_api_graphics_ui();
  test_api_input();
  test_api_mesh_radio();
  test_api_navigation();
  test_api_networking();
  test_api_security();
  test_world1_runtime_hooks();

  if (g_failures != 0) {
    std::fprintf(stderr, "TestApiLayers: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("TestApiLayers: PASS\n");
  return 0;
}
