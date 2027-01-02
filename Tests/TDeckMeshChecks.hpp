// Layer: Verification — radio configuration, two real wire codecs and daemon delivery.
#pragma once
namespace mesh_api = gbx::api::mesh_radio;
namespace mesh_svc = gbx::environment::mesh_radio_service;

void VerifyRadioProfile(sys::TDeckRadioAudioPump& pump, ui_apps::DesktopShellLiveContext& live,
                        mesh_svc::MeshDaemon& daemon) noexcept
{
    using P = mesh_api::ModemPresetKind;
    using B = hr::Sx1262Bandwidth;
    const auto& rf = pump.Radio().ActiveProfile();
    Check(pump.RadioReady() && daemon.ActiveRegion() == mesh_api::RadioRegionCode::Us915 &&
              rf.frequencyHz == mesh_api::kMeshCoreUsDefaultFrequencyHz &&
              rf.syncWord == mesh_api::kMeshCoreSyncWord,
          "OOBE region on SX1262 and daemon");
    const auto count = pump.Radio().ProfileSwitchCount();
    Check(live.configureRadio(live.hostCtx, {0U, P::MeshCoreEuNarrow, 17}) &&
              rf.bandwidth == B::Bw62k5 && rf.codingRate == hr::Sx1262CodingRate::Cr4_8 &&
              rf.spreadingFactor == 8U && rf.txPowerDbm == 17 && rf.preambleLength == 8U &&
              pump.Radio().ProfileSwitchCount() > count,
          "Narrow radio preset reaches hardware");
    Check(!live.configureRadio(live.hostCtx, {3U, P::MeshCoreStandard, 15}) &&
              daemon.ActivePreset() == P::MeshCoreEuNarrow && rf.bandwidth == B::Bw62k5,
          "Reject unsupported region");
    auto busy = hr::Esp32S3Sx1262Driver::kDefaultBusyTimeoutPolls;
    pump.AttachLoraGpioHooks({&busy,
                              [](void* ptr) noexcept
                              {
                                  auto& left = *static_cast<std::uint32_t*>(ptr);
                                  if (!left)
                                  {
                                      return false;
                                  }
                                  --left;
                                  return true;
                              },
                              nullptr, nullptr, nullptr});
    Check(!live.configureRadio(live.hostCtx, {2U, P::MeshCoreStandard, 22}) && pump.RadioReady() &&
              daemon.ActivePreset() == P::MeshCoreEuNarrow && rf.bandwidth == B::Bw62k5 &&
              live.radio.region == 0U,
          "BUSY timeout rolls back hardware, pipe, daemon and UI");
    Check(live.configureRadio(live.hostCtx, {2U, P::MeshCoreStandard, 22}) && rf.txPowerDbm == 16 &&
              rf.bandwidth == B::Bw250k && daemon.CurrentRfParams().bandwidthHz == 250000U,
          "AS923 power clamped");
    pump.AttachLoraGpioHooks({});
}

void VerifyMeshCore(sys::TDeckRuntimeAssembly& a, ui_apps::DesktopShellLiveContext& live,
                    mesh_svc::MeshDaemon& daemon, ui_apps::DesktopShell& shell) noexcept
{
    using Codec = mesh_api::MeshCoreCodec;
    mesh_svc::VirtualLoraPipe pipe{};
    Check(daemon.AttachPipe(pipe).is_ok(), "Connect daemon to test RF medium");
    const auto rf = daemon.CurrentRfParams();
    const auto peer = pipe.RegisterEndpoint(rf).value();
    constexpr std::uint32_t src = 0x12345U;
    std::array<std::uint8_t, 256U> wire{};
    const auto n =
        Codec::EncodeDirectWire(src, daemon.LocalNodeNumber(), 31U, "test rx", false, false, wire);
    Check(n.has_value() && pipe.Transmit(peer, rf, {wire.data(), *n}, -64, 11).is_ok() &&
              pipe.Transmit(peer, rf, {wire.data(), *n}, -64, 11).is_ok(),
          "Synthetic RX");
    shell.OpenApp(ui_apps::ActiveAppId::MeshCommunicator, 1300U);
    mesh_api::NodeRecord beacon{};
    beacon.identity = mesh_api::NodeIdentity::from_node_number32(123U);
    (void)daemon.MutableNodeDirectory().Upsert(beacon);
    (void)daemon.Pump(1400U);
    a.TickCore0(1400U);
    auto& ctrl = live.mesh->Controller();
    const auto* node = ctrl.FindNodeByNumber32(src);
    Check(ctrl.FindNodeByNumber32(123U) && node && node->last_rssi_dbm == -64 &&
              node->last_snr_quarter_db == 11 && ctrl.TotalUnreadCount() == 1U &&
              ctrl.ThreadCount() == 3U && ctrl.ThreadAt(2U)->lastPreview.view() == "test rx",
          "Live node metrics, preview and dedup");
    Check(ctrl.SelectThread(2U).is_ok(), "Direct peer selected");
    (void)daemon.QueueDirectText(src, "advance ID", false, 3U, 1400U);
    (void)daemon.Pump(1400U);
    mesh_svc::PipeRxFrame out{};
    (void)pipe.Receive(peer, out);
    using K = ui_apps::ShellKey;
    for (auto key : {K::Menu, K::Up, K::Up, K::Enter})
    {
        shell.HandleInput({key, 0, true}, 1400U);
    }
    Check(live.meshStatus.view().starts_with("Pending"), "Ping pending without fake ACK");
    (void)daemon.Pump(1410U);
    std::uint8_t hops = 0U;
    const auto sent = pipe.Receive(peer, out);
    const auto msg = Codec::DecodeDirectWire(out.DataSpan(), hops);
    Check(sent.has_value() && *sent && msg.has_value() && msg->TextView() == "PING" &&
              msg->recipientNode32 == src && msg->WantAck() &&
              msg->senderNode32 == daemon.LocalNodeNumber(),
          "Exactly one direct MeshCore envelope");
    if (msg.has_value())
    {
        const auto ack =
            Codec::EncodeDirectWire(src, msg->senderNode32, msg->packetId, "", false, true, wire);
        Check(ack.has_value() && pipe.Transmit(peer, rf, {wire.data(), *ack}).is_ok(),
              "Receive real ACK");
        (void)daemon.Pump(1460U);
        a.TickCore0(1460U);
        Check(ctrl.PendingAckCount() == 0U && live.meshStatus.view().starts_with("Receipt #1") &&
                  live.meshStatus.view().ends_with("60 ms"),
              "Map daemon ID to controller ID and measured time");
    }
    shell.ReturnHome();
}

void VerifyMesh(sys::TDeckRuntimeAssembly& a, ui_apps::DesktopShellLiveContext& live,
                sys::TDeckLiveServices& services, ui_apps::DesktopShell& shell) noexcept
{
    auto& daemon = services.Mesh();
    auto& ctrl = live.mesh->Controller();
    VerifyRadioProfile(*a.RadioAudio(), live, daemon);
    VerifyMeshCore(a, live, daemon, shell);
    mesh_svc::VirtualLoraPipe pipe{};
    Check(daemon.AttachPipe(pipe).is_ok() && live.mesh->SwitchProtocol().has_value(),
          "Switch to Meshtastic");
    const auto rf = daemon.CurrentRfParams();
    const auto peer = pipe.RegisterEndpoint(rf).value();
    Check(ctrl.UpsertThread(77U, daemon.ActiveProtocol(), "peer").is_ok() &&
              ctrl.SelectThread(3U).is_ok(),
          "Meshtastic direct thread");
    std::array<std::uint8_t, 256U> wire{};
    Check(live.mesh->ComposeTransmit("TRACE", wire, 1460U).has_value(), "Submit route probe");
    (void)daemon.Pump(1500U);
    mesh_svc::PipeRxFrame out{};
    const auto sent = pipe.Receive(peer, out);
    mesh_api::MeshtasticPacket pkt{};
    std::uint8_t port = 0U, hops = 0U;
    using Codec = mesh_api::MeshtasticCodec;
    const auto body = Codec::DecodePortWire(out.DataSpan(), pkt, port, hops);
    Check(sent.has_value() && *sent && body.has_value() && port == Codec::kPortTextMessage &&
              pkt.fromNode == daemon.LocalNodeNumber() && pkt.toNode == 77U && pkt.flags.wantAck &&
              pkt.flags.hopLimit == 3U && body->size() == 5U &&
              !std::memcmp(body->data(), "TRACE", 5U),
          "Single Meshtastic encoding preserves text, destination and flags");
    for (auto now : {2000U, 3100U, 5200U, 9400U})
    {
        (void)daemon.Pump(now);
        a.TickCore0(now);
    }
    Check(live.meshStatus.view().starts_with("Timeout") && ctrl.PendingAckCount() == 0U &&
              !ctrl.LatestTraceroute().hasReport,
          "Delivery timeout without a synthetic route");
    std::array<std::uint8_t, 11264U> buffer{};
    Check(live.mesh->LoadState(buffer).is_ok() && ctrl.ThreadCount() == 4U, "Mesh cache restored");
}
