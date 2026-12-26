/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestAppsMessengersWave1B.cpp
 *
 * Unit tests for Wave 1B Mesh and Telegram messenger application models.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>

#include "gbx/Applications/MeshCommunicator/MeshChatController.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramChatController.hpp"
#include "gbx/Foundation/Status.hpp"

namespace
{

int g_failures = 0;

void ExpectTrue(bool cond, const char* expr, int line) noexcept
{
    if (!cond)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL line %d: %s\n", line, expr));
        ++g_failures;
    }
}

#define CHECK(expr) ExpectTrue((expr), #expr, __LINE__)

void TestMeshChatLifecycle()
{
    using namespace gbx::apps::mesh_communicator;
    using gbx::api::mesh_radio::MeshProtocolKind;
    using gbx::api::mesh_radio::NodeIdentity;
    using gbx::api::mesh_radio::NodeRecord;

    MeshChatController ctrl{0x11223344U};
    CHECK(ctrl.ActiveProtocol() == MeshProtocolKind::MeshCore);
    CHECK(ctrl.UpsertThread(0xAABBCCDDU, MeshProtocolKind::MeshCore, "BaseCamp").is_ok());
    CHECK(ctrl.UpsertThread(0x55667788U, MeshProtocolKind::Meshtastic, "RelayEast").is_ok());
    CHECK(ctrl.ThreadCount() == 2U);
    CHECK(ctrl.SetThreadDraft(1U, "Hold position").is_ok());

    std::array<std::uint8_t, 256U> wire{};
    const auto tx = ctrl.ComposeWireMessage("Ping alpha", wire, 1000ULL);
    CHECK(tx.has_value());
    CHECK(tx.value().wireBytes > 0U);
    CHECK(ctrl.PendingAckCount() == 1U);

    // Hot-switch marks previous protocol thread as parked while preserving inactive draft.
    CHECK(ctrl.HotSwitchProtocol() == MeshProtocolKind::Meshtastic);
    CHECK(ctrl.SwitchCount() == 1U);
    CHECK(ctrl.ThreadAt(0U)->parked);
    CHECK(!ctrl.ThreadAt(1U)->parked);
    CHECK(ctrl.ThreadAt(1U)->draftUtf8.view() == "Hold position");

    NodeRecord n1{};
    n1.identity = NodeIdentity::from_node_number32(0xAABBCCDDU);
    n1.protocol = MeshProtocolKind::MeshCore;
    NodeRecord n2{};
    n2.identity = NodeIdentity::from_node_number32(0x55667788U);
    n2.protocol = MeshProtocolKind::Meshtastic;
    CHECK(ctrl.UpsertNode(n1).has_value());
    CHECK(ctrl.UpsertNode(n2).has_value());
    CHECK(ctrl.NodeCount() == 2U);

    ctrl.SetNodeFilter(NodeFilterMode::Meshtastic);
    std::array<NodeRecord, 4U> snap{};
    CHECK(ctrl.SnapshotFilteredNodes(snap) == 1U);

    TracerouteSummary tr{};
    tr.protocol = MeshProtocolKind::Meshtastic;
    tr.targetNode32 = 0x55667788U;
    tr.outboundHops = 2U;
    tr.returnHops = 1U;
    tr.roundTripMs = 410U;
    CHECK(ctrl.RecordTracerouteSummary(tr).is_ok());
    CHECK(ctrl.LatestTraceroute().hasReport);
}

void TestMeshChatCheckpoint()
{
    using namespace gbx::apps::mesh_communicator;
    using gbx::api::mesh_radio::MeshProtocolKind;

    MeshChatController src{0x44332211U};
    CHECK(src.UpsertThread(0x01020304U, MeshProtocolKind::MeshCore, "Field").is_ok());
    CHECK(src.SetThreadDraft(0U, "Draft saved").is_ok());
    (void)src.HotSwitchProtocol();

    static std::array<std::uint8_t, 16384U> env{};
    static std::array<std::uint8_t, 16384U> scratch{};
    const auto saved = src.SaveCheckpoint(env, scratch);
    CHECK(saved.has_value());
    if (!saved.has_value())
    {
        return;
    }

    MeshChatController dst{};
    CHECK(dst.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()}).is_ok());
    CHECK(dst.ActiveProtocol() == MeshProtocolKind::Meshtastic);
    CHECK(dst.ThreadCount() == 1U);
    CHECK(dst.ThreadAt(0U) != nullptr && dst.ThreadAt(0U)->draftUtf8.view() == "Draft saved");

    // Corrupt a payload byte and verify atomic rejection leaves dst intact.
    env[saved.value() - 1U] ^= 0xFFU;
    CHECK(!dst.RestoreCheckpoint(std::span<const std::uint8_t>{env.data(), saved.value()}).is_ok());
    CHECK(dst.ThreadCount() == 1U);
}

void TestTelegramController()
{
    using namespace gbx::apps::telegram_communicator;

    TelegramChatController tg{};
    CHECK(tg.AddFolder(1U, "Work").is_ok());
    CHECK(tg.AddDialog(101LL, 1U, DialogKind::DirectUser, "Alice").is_ok());
    CHECK(tg.AddDialog(202LL, 0U, DialogKind::Group, "FieldOps", true, false).is_ok());
    CHECK(tg.SelectFolder(1U).is_ok());
    CHECK(tg.CountVisibleDialogs() == 1U);
    CHECK(tg.SelectFolder(0U).is_ok());
    CHECK(tg.CountVisibleDialogs() == 2U);

    CHECK(tg.SaveDraft(101LL, "On my way", 0LL).is_ok());
    CHECK(tg.FindDraft(101LL) != nullptr);

    MediaPreviewMeta media{77ULL, 160U, 120U, 160U * 120U * 2U, true};
    const auto incoming = tg.IngestIncoming(202LL, "Bob", "Check map tile", 0LL, &media);
    CHECK(incoming.has_value());
    CHECK(tg.TotalUnmutedUnread() == 1U);

    const auto outgoing = tg.QueueOutgoing(101LL, "Copy that", incoming.value());
    CHECK(outgoing.has_value());
    CHECK(tg.OutboxCount() == 1U);
    CHECK(tg.FindDialog(101LL)->hasQueuedOutbox);
    CHECK(tg.UpdateReceipt(outgoing.value(), DeliveryReceipt::Delivered).is_ok());
    CHECK(tg.OutboxCount() == 0U);

    std::array<SearchMatch, 8U> hits{};
    CHECK(tg.SearchLocal("map", hits) == 1U);
    CHECK(tg.SearchLocal("alice", hits) == 1U);
}

void TestTelegramCheckpoint()
{
    using namespace gbx::apps::telegram_communicator;

    TelegramChatController src{};
    CHECK(src.AddFolder(1U, "Ops").is_ok());
    CHECK(src.AddDialog(10LL, 1U, DialogKind::Channel, "MeshNews").is_ok());
    CHECK(src.SaveDraft(10LL, "Pending note").is_ok());
    CHECK(src.IngestIncoming(10LL, "Mod", "Firmware ready").has_value());

    std::array<std::uint8_t, TelegramChatController::kMaxCheckpointPayloadBytes + 64U> env{};
    const auto bytes = src.SaveCheckpoint(env);
    CHECK(bytes.has_value());

    TelegramChatController dst{};
    CHECK(dst.LoadCheckpoint(std::span<const std::uint8_t>{env.data(), bytes.value()}).is_ok());
    CHECK(dst.FolderCount() == 1U);
    CHECK(dst.DialogCount() == 1U);
    CHECK(dst.MessageCount() == 1U);
    CHECK(dst.FindDraft(10LL) != nullptr);
    CHECK(dst.FindDraft(10LL)->text.view() == "Pending note");

    env[bytes.value() - 1U] ^= 0x5AU;
    CHECK(!dst.LoadCheckpoint(std::span<const std::uint8_t>{env.data(), bytes.value()}).is_ok());
    CHECK(dst.DialogCount() == 1U);
}

} // namespace

int main()
{
    TestMeshChatLifecycle();
    TestMeshChatCheckpoint();
    TestTelegramController();
    TestTelegramCheckpoint();
    if (g_failures != 0)
    {
        static_cast<void>(
            std::fprintf(stderr, "TestAppsMessengersWave1B FAILED (%d)\n", g_failures));
        return 1;
    }
    static_cast<void>(std::printf("TestAppsMessengersWave1B PASSED\n"));
    return 0;
}
