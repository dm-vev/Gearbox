/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests (Host ASan + UBSan)
 * Module: TestStage4AppsLiveWiring
 * File:   TestStage4AppsLiveWiring.cpp
 *
 * End-to-end Host verification suite exercising all 17 live-wired Stage 4B
 * application bindings under ASan + UBSan.
 */

#include "Stage4LiveTestHarness.hpp"

namespace
{
using namespace gbx::foundation;
using namespace gbx::test::stage4;
int gFailures = 0;

void Check(bool ok, const char* expr, int line) noexcept
{
    if (!ok)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL line %d: %s\n", line, expr));
        ++gFailures;
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

} // namespace
#include "Stage4CommsChecks.hpp"
#include "Stage4FileChecks.hpp"
#include "Stage4ShellChecks.hpp"
namespace
{
void TestShellLive() noexcept
{
    ShellFixture f{};
    f.Draw();
    CHECK(f.Header(0, 0) && !f.Find(Kind::VoicemailPill));
    CHECK(f.Row(0) == "Mail unavailable" && f.Row(2) == "Calendar unavailable");
    CHECK(f.Row(4) == "Wi-Fi disconnected" && f.shell.Launcher().TotalUnreadCount() == 0);
    AllServicePorts ports{};
    gbx::apps::mesh_communicator::MeshChatController mesh{};
    gbx::apps::mesh_communicator::MeshLiveBinding radio{mesh, ports};
    gbx::apps::mail_client::MailInboxModel mail{};
    gbx::apps::mail_client::MailLiveBinding inbox{mail, ports};
    gbx::apps::telegram_communicator::TelegramChatController tg{};
    gbx::apps::telegram_communicator::TelegramLiveBinding telegram{tg, ports};
    f.live.mail = &inbox;
    f.live.telegram = &telegram;
    f.live.mesh = &radio;
    using Dialog = gbx::apps::telegram_communicator::DialogKind;
    CHECK(tg.AddDialog(1, 0, Dialog::Group, "First").is_ok());
    CHECK(tg.AddDialog(2, 0, Dialog::Group, "Second").is_ok());
    CHECK(tg.IngestIncoming(2, "Peer", "Hello").has_value());
    CHECK(mail.AddMessage({}).is_ok());
    using namespace gbx::api::mesh_radio;
    CHECK(mesh.UpsertThread(8, MeshProtocolKind::MeshCore, "First").is_ok());
    std::array<std::uint8_t, 256> wire{};
    const auto n = MeshCoreCodec::EncodeDirectWire(9, 8, 1, "Mesh", false, false, wire);
    CHECK(n && mesh.IngestWireMessage(MeshProtocolKind::MeshCore, {wire.data(), *n}, 1));
    f.shell.Tick(1000);
    CHECK(f.shell.NeedsRender(1000));
    f.Draw();
    CHECK(f.Header(0, 3) && f.Find(Kind::VoicemailPill));
    CHECK(f.Row(0) == "Inbox" && f.Row(1) == "Mail (1)" && f.Row(3) == "Mesh (1) · Telegram (1)");
    CHECK(f.shell.Launcher().TotalUnreadCount() == 3);
    f.shell.SetHomeMode(ds::e72_ui::E72HomeMode::Personal);
    f.Draw();
    CHECK(f.Row(1) == "Telegram (1)" && f.Row(3) == "Mesh (1)");
    CHECK(tg.SetDialogMuted(2, true).is_ok() && mail.SetRead(1, true).is_ok());
    CHECK(mesh.SelectThread(1).is_ok());
    mesh.MarkActiveRead();
    f.shell.SetHomeMode(ds::e72_ui::E72HomeMode::Business);
    f.Draw();
    CHECK(f.Header(0, 0) && !f.Find(Kind::VoicemailPill) && f.Row(1) == "No unread mail");
    f.VerifyBadgeLimit(tg);
    f.VerifyWlan();
    f.VerifyRadio();
    f.VerifyMenu();
}

void TestFileManagerLive() noexcept
{
    using namespace gbx::apps::file_manager;
    MemFs mem{};
    (void)mem.Put("/sd", {}, true);
    (void)mem.Put("/flash", {}, true);
    const std::string_view txt = "live";
    (void)mem.Put("/sd/note.md", {reinterpret_cast<const std::uint8_t*>(txt.data()), txt.size()});
    (void)mem.Put("/sd/app.gbx", {});
    FakeFmPort port{mem};
    FileBrowserLiveVfs fm{port};
    CHECK(fm.NavigateTo("/sd").is_ok() && fm.EntryCount() == 2U);
    CHECK(fm.NavigateTo("/sd/../flash").code() == StatusCode::AccessDenied);
    CHECK(fm.CreateDirectory("sub").is_ok() && fm.EntryCount() == 3U);
    fm.MoveCursor(1, 2);
    CHECK(fm.OpenSelected().value() == OpenActionKind::LaunchAppGbx);
    fm.MoveCursor(1, 2);
    std::array<std::uint8_t, 64U> scratch{};
    CHECK(fm.StageSelected(ClipboardOp::Copy).is_ok() && fm.NavigateTo("/sd/sub").is_ok());
    CHECK(fm.PasteIntoCurrent(scratch).is_ok() && fm.RenameSelected("renamed.md").is_ok());
    std::array<char, 96U> info{};
    CHECK(fm.FormatSelectedInfo(info).has_value() && fm.DeleteSelected().is_ok());
    CHECK(fm.NavigateTo("/flash").is_ok() &&
          fm.CreateDirectory("bad").code() == StatusCode::ReadOnlyFileSystem);
}

void TestBooksLive() noexcept
{
    struct BookPort final : gbx::apps::book_reader::IBookStoragePort
    {
        MemFs& fs;
        explicit BookPort(MemFs& m) noexcept
            : fs(m)
        {
        }
        Expected<std::size_t>
        ListBooks(std::string_view,
                  std::span<gbx::apps::book_reader::BookCatalogEntry> o) noexcept override
        {
            (void)o[0].path.assign("/sd/books/demo.fb2");
            (void)o[0].filename.assign("demo.fb2");
            (void)o[1].path.assign("/sd/books/skip.bin");
            (void)o[1].filename.assign("skip.bin");
            return 2U;
        }
        Expected<std::size_t> ReadFile(std::string_view p,
                                       std::span<std::uint8_t> o) noexcept override
        {
            return fs.Get(p, o);
        }
        Status WriteFile(std::string_view p, std::span<const std::uint8_t> d) noexcept override
        {
            return fs.Put(p, d, false);
        }
    };
    MemFs mem{};
    const std::string_view fb2 =
        "<title>Signal &amp; Light</title><p>Hello &lt;world&gt;</p><script>x</script>";
    (void)mem.Put("/sd/books/demo.fb2",
                  {reinterpret_cast<const std::uint8_t*>(fb2.data()), fb2.size()});
    BookPort bp{mem};
    gbx::apps::book_reader::BookLibrarySession lib{bp};
    CHECK(lib.RefreshLibrary().is_ok() && lib.BookCount() == 1U);
    gbx::apps::book_reader::BookReaderEngine eng{};
    gbx::apps::book_reader::BookReaderEngine eng2{};
    std::array<std::uint8_t, 512U> raw{};
    std::array<std::uint8_t, 512U> bmk{};
    std::array<char, 512U> parsed{};
    CHECK(lib.OpenBookAt(0U, eng, raw, parsed, bmk).is_ok() && eng.GetChapterCount() == 1U);
    CHECK(eng.GetPageText(0U).find("Signal & Light") != std::string_view::npos);
    CHECK(eng.GetPageText(0U).find("Hello <world>") != std::string_view::npos);
    CHECK(eng.AddBookmark(0U, "intro").has_value() && lib.SaveBookmarks(eng, bmk).is_ok());
    CHECK(lib.OpenBookAt(0U, eng2, raw, parsed, bmk).is_ok() && eng2.GetBookmarkCount() == 1U);
}

void TestPimLive() noexcept
{
    struct PimPort final : gbx::apps::pocket_pim::IPimStoragePort
    {
        MemFs& fs;
        explicit PimPort(MemFs& m) noexcept
            : fs(m)
        {
        }
        Expected<std::size_t> ReadFile(std::string_view p, std::span<char> o) noexcept override
        {
            return fs.Get(p, {reinterpret_cast<std::uint8_t*>(o.data()), o.size()});
        }
        Status WriteFile(std::string_view p, std::string_view t) noexcept override
        {
            return fs.Put(p, {reinterpret_cast<const std::uint8_t*>(t.data()), t.size()});
        }
    };
    struct AlarmSink final : gbx::apps::pocket_pim::IPimAlarmSink
    {
        std::uint32_t count{0U};
        Status RegisterAlarm(std::uint32_t, std::uint32_t, std::uint16_t,
                             std::string_view) noexcept override
        {
            return (++count, Status::ok());
        }
        Status CancelAlarm(std::uint32_t) noexcept override { return Status::ok(); }
    };
    MemFs mem{};
    PimPort pp{mem};
    AlarmSink alarms{};
    gbx::apps::pocket_pim::PimNotebookModel p1{};
    gbx::apps::pocket_pim::PimNotebookModel p2{};
    CHECK(p1.AddContact("Alice", "@alice", "+1555").has_value());
    CHECK(p1.AddNote("Field", "Check battery", 20261226U).has_value());
    CHECK(p1.AddTask("Pack LoRa", 1U, 20261227U).has_value());
    CHECK(p1.AddEvent(20261226U, 600U, 45U, "Radio Net").has_value());
    std::array<char, 512U> scratch{};
    CHECK(gbx::apps::pocket_pim::PimStorageSync::SaveAll(p1, pp, scratch).is_ok());
    CHECK(gbx::apps::pocket_pim::PimStorageSync::LoadAll(p2, pp, scratch, &alarms).is_ok());
    CHECK(p2.GetContactCount() == 1U && p2.GetNoteCount() == 1U && p2.GetTaskCount() == 1U);
    CHECK(p2.GetEventCount() == 1U && alarms.count == 1U);
    gbx::apps::pocket_pim::GlobalSearchIndex idx{};
    idx.IndexPimModel(p2);
    std::array<gbx::apps::pocket_pim::GlobalSearchEntry, 4U> hits{};
    CHECK(idx.Query("radio", hits) == 1U);
    VerifyCalendar(pp);
}

void TestMapsMediaLive() noexcept
{
    struct GpxSink final : gbx::apps::offline_maps::IGpxTrackSink
    {
        std::uint32_t pts{0U};
        Status BeginTrack(std::string_view) noexcept override { return Status::ok(); }
        Status AppendTrackPoint(const gbx::apps::offline_maps::GpsFix&) noexcept override
        {
            return (++pts, Status::ok());
        }
        Status EndTrack() noexcept override { return Status::ok(); }
    };
    gbx::apps::offline_maps::MapTileViewer viewer{};
    GpxSink gpx{};
    gbx::apps::offline_maps::MapLiveOverlay maps{viewer, nullptr, &gpx};
    CHECK(maps.StartGpxRecording("hike").is_ok());
    gbx::api::navigation::GnssFix fix{};
    fix.quality = gbx::api::navigation::FixQuality::Fix3D;
    fix.coordinate.latitude_e7 = 557558000;
    fix.coordinate.longitude_e7 = 376173000;
    fix.satellites_used = 7U;
    fix.hdop_hundredths = 120U;
    maps.IngestGnssFix(fix, 1000ULL, true);
    std::array<std::uint16_t, 256U> row{};
    CHECK(viewer.GetGpsFix().valid && maps.RecordedPointCount() == 1U);
    CHECK(!maps.ReadOrFallbackTileRow(14U, 0U, 0U, 0U, row));
    CHECK(maps.IngestMeshNodePosition(42U, "K3PL", 557500000, 376100000, -80, 1000ULL).is_ok());
    CHECK(maps.StopGpxRecording().is_ok());

    gbx::apps::media_player::RmsVuMeter vu{};
    std::array<std::int16_t, 4U> pcm{10000, -10000, 10000, -10000};
    CHECK(vu.PushPcmFrame(pcm) == 10000U && vu.LevelSegments(24U) >= 6U);
}

void TestEmulatorsLive() noexcept
{
    struct EmuPort final : gbx::apps::emulators::IEmulatorStoragePort,
                           gbx::apps::emulators::IEmulatorAudioSink
    {
        MemFs fs{};
        std::size_t pcmSamples{0U};
        Expected<std::size_t>
        ListRoms(std::string_view,
                 std::span<gbx::apps::emulators::RomCatalogEntry>) noexcept override
        {
            return 0U;
        }
        Expected<std::size_t> ReadBinary(std::string_view p,
                                         std::span<std::uint8_t> o) noexcept override
        {
            return fs.Get(p, o);
        }
        Status WriteBinary(std::string_view p, std::span<const std::uint8_t> d) noexcept override
        {
            return fs.Put(p, d);
        }
        Status SubmitPcmSamples(std::span<const std::int16_t> s, std::uint32_t) noexcept override
        {
            return (pcmSamples += s.size(), Status::ok());
        }
    };
    EmuPort ep{};
    gbx::apps::emulators::EmulatorLiveLibrary emuLib{ep, &ep};
    std::array<std::int16_t, 16U> beep{};
    CHECK(emuLib.EmitSquareWaveBeep(beep, 16000U, 440U, 8000).is_ok() && ep.pcmSamples == 16U);
    std::array<std::uint8_t, 32768U> gbRom{};
    gbRom[0x147U] = 0x13U;
    std::array<std::uint8_t, 16384U> gbSram{};
    gbx::apps::emulators::GameBoyMbcCartridge mbc3{};
    CHECK(mbc3.Mount(gbRom, gbSram).is_ok());
    mbc3.Write(0x0000U, 0x0AU);
    mbc3.Write(0x4000U, 0x08U);
    mbc3.Write(0xA000U, 58U);
    mbc3.TickRtcSeconds(5U);
    CHECK(mbc3.Read(0xA000U) == 3U && emuLib.SaveSram(0x1234U, {gbSram.data(), 16U}).is_ok());
    mbc3.Write(0x6000U, 0x00U);
    mbc3.Write(0x6000U, 0x01U);
    mbc3.TickRtcSeconds(10U);
    CHECK(mbc3.Read(0xA000U) == 3U);
    mbc3.Write(0x4000U, 0x0CU);
    mbc3.Write(0xA000U, 0x40U);
    mbc3.TickRtcSeconds(86400U);
    mbc3.Write(0x4000U, 0x08U);
    CHECK(mbc3.Read(0xA000U) == 13U);

    std::array<std::uint8_t, 16U + 65536U + 16384U> ines{};
    ines[0] = 'N';
    ines[1] = 'E';
    ines[2] = 'S';
    ines[3] = 0x1AU;
    ines[4] = 4U;
    ines[5] = 2U;
    ines[6] = 0x10U;
    gbx::apps::emulators::NesBankedCartridge nes{};
    CHECK(nes.MountInes(ines).is_ok() && nes.MapperNumber() == 1U);
    for (int i = 0; i < 5; ++i)
    {
        nes.WritePrgRegister(0xE000U, static_cast<std::uint8_t>((2U >> i) & 1U));
    }
    for (int i = 0; i < 5; ++i)
    {
        nes.WritePrgRegister(0xA000U, static_cast<std::uint8_t>((3U >> i) & 1U));
    }
    CHECK(nes.ActivePrgBank() == 2U && nes.ActiveChrBank0() == 3U);
    std::array<std::uint8_t, 128U> z5{};
    z5[0] = 5U;
    z5[7] = 0x40U;
    gbx::apps::emulators::ZMachinePagedStory zStory{};
    CHECK(zStory.Mount(z5).is_ok() && zStory.UnpackRoutineAddr(10U) == 40U);
}

void TestShellTerminalLive() noexcept
{
    struct NetPort final : gbx::apps::shell::IShellNetPort
    {
        Expected<std::size_t> Reply(std::string_view s, std::span<char> o) noexcept
        {
            std::memcpy(o.data(), s.data(), s.size() + 1U);
            return s.size();
        }
        Expected<std::size_t> Ping(std::string_view, std::span<char> o) noexcept override
        {
            return Reply("pong\n", o);
        }
        Expected<std::size_t> WifiCommand(std::string_view, std::string_view,
                                          std::span<char> o) noexcept override
        {
            return Reply("up\n", o);
        }
        Expected<std::size_t> ResolveDns(std::string_view, std::span<char> o) noexcept override
        {
            return Reply("1.1.1.1\n", o);
        }
        Expected<std::size_t> HttpGet(std::string_view, std::span<char> o) noexcept override
        {
            return Reply("200\n", o);
        }
    };
    gbx::apps::shell::ShellCommandRunner runner{};
    NetPort net{};
    gbx::apps::shell::ShellLiveSession sh{runner, nullptr, &net};
    std::array<char, 64U> buf{};
    CHECK(sh.ExecuteLive("ping 1.1.1.1", buf).has_value() &&
          sh.ExecuteLive("wifi status", buf).has_value());
    CHECK(sh.ExecuteLive("dns a.b", buf).has_value() &&
          sh.ExecuteLive("http https://a.b", buf).has_value());

    struct TermPort final : gbx::apps::terminal::ITerminalSshPort,
                            gbx::apps::terminal::ITerminalSerialPort
    {
        bool c{false};
        bool o{false};
        Status Connect(const gbx::apps::terminal::SshTarget&, std::string_view) noexcept override
        {
            return (c = true, Status::ok());
        }
        Expected<std::size_t> Send(std::span<const char> b) noexcept override { return b.size(); }
        Expected<std::size_t> PollReceive(std::span<char>) noexcept override { return 0U; }
        void Disconnect() noexcept override { c = false; }
        bool IsConnected() const noexcept override { return c; }
        Status Open(std::uint32_t) noexcept override { return (o = true, Status::ok()); }
        Expected<std::size_t> Write(std::span<const char> b) noexcept override { return b.size(); }
        Expected<std::size_t> Read(std::span<char>) noexcept override { return 0U; }
        void Close() noexcept override { o = false; }
        bool IsOpen() const noexcept override { return o; }
    };
    gbx::apps::terminal::Vt100TerminalCore vt{};
    TermPort tp{};
    gbx::apps::terminal::TerminalLiveSession term{vt, &tp, &tp};
    CHECK(term.ConnectSsh("u@h:22", "").code() == StatusCode::InvalidArgument);
    CHECK(term.ConnectSsh("u@h:22", "k1").is_ok() && term.OpenSerialMonitor(115200U).is_ok());
    term.CycleTab(1);
    term.ScrollToBottom();
}

void TestCommsProfilesGamesLive() noexcept
{
    AllServicePorts p{};
    gbx::apps::mesh_communicator::MeshChatController mesh{};
    gbx::apps::mesh_communicator::MeshLiveBinding mLive{mesh, p};
    CHECK(mesh.UpsertThread(0x22U, gbx::api::mesh_radio::MeshProtocolKind::MeshCore, "N").is_ok());
    std::array<std::uint8_t, 256U> wire{};
    CHECK(mLive.ComposeTransmit("hi", wire, 100ULL).has_value() && mLive.TxSentCount() == 1U);
    p.failTx = true;
    CHECK(!mLive.ComposeTransmit("off", wire, 200ULL).has_value() &&
          mLive.OutboxQueuedCount() == 1U);

    gbx::apps::telegram_communicator::TelegramChatController tg{};
    gbx::apps::telegram_communicator::TelegramLiveBinding tgLive{tg, p};
    gbx::apps::mail_client::MailInboxModel mail{};
    gbx::apps::mail_client::MailLiveBinding mailLive{mail, p};
    gbx::apps::rss_reader::RssFeedStore rss{};
    gbx::apps::rss_reader::RssLiveBinding rssLive{rss, p};
    gbx::apps::ai_assistant::AiSessionModel ai{};
    gbx::apps::ai_assistant::AiLiveBinding aiLive{ai, p};
    CHECK(aiLive.SubmitPrompt("status?", 50ULL).has_value() && tgLive.IsMediaCached(1ULL));
    CHECK(mail.SetDraft("a@b", "First", "body1").is_ok() &&
          mailLive.SendDraftToOutbox(10ULL).has_value());
    CHECK(mail.SetDraft("c@d", "Second", "body2").is_ok() &&
          mailLive.SendDraftToOutbox(20ULL).has_value());
    CHECK(p.queuedMailCount == 2U && p.queuedMailSubjects[0].view() == "First" &&
          p.queuedMailSubjects[1].view() == "Second");
    CHECK(mailLive.ListCursor() == 0U && rssLive.FeedCursor() == 0U);

    gbx::apps::profiles::ProfileSwitcherModel prof{};
    gbx::apps::profiles::ProfileLiveBinding pLive{prof, p};
    CHECK(pLive.ApplyProfile(gbx::apps::profiles::ProfileId::Outdoor).is_ok() && p.lastBl == 100U);
    CHECK(pLive.ActivateTimedSilent(100ULL, 50ULL).is_ok() && pLive.Tick(200ULL).is_ok() &&
          p.lastBl == 100U);

    gbx::apps::launcher::LauncherModel lnch{};
    gbx::apps::launcher::LauncherLiveBinding lLive{lnch, p};
    CHECK(lLive.SyncPackages().value() == 1U && lnch.TotalUnreadCount() == 3U);

    CHECK(gbx::apps::native_games::ArcadeSavePersistence::SaveScores({420U, 99U}, p).is_ok());
    CHECK(gbx::apps::native_games::ArcadeSavePersistence::LoadScores(p)->snakeBest == 420U);
    CHECK(gbx::apps::roguelike::DungeonSavePersistence::SaveBestRun({7U, 4U, 350U}, p).is_ok());
    CHECK(gbx::apps::roguelike::DungeonSavePersistence::LoadBestRun(p)->maxDepth == 7U);
}
} // namespace

int main() noexcept
{
    TestServiceIsolation();
    TestCommsFailure();
    TestArticleRecovery();
    TestShellLive();
    TestFileManagerLive();
    TestFileSelection();
    TestBooksLive();
    TestPimLive();
    TestMapsMediaLive();
    TestEmulatorsLive();
    TestShellTerminalLive();
    TestCommsProfilesGamesLive();
    return gFailures == 0 ? 0 : 1;
}
