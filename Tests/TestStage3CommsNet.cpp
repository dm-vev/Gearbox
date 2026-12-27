/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan+UBSan Suite
 * Module: TestStage3Comms
 * File:   TestStage3CommsNet.cpp
 *
 * Host verification tests for bare-metal TCP/IP, TLS 1.3, Wi-Fi vault, and CompanionSync.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/CborMiniCodec.hpp"
#include "gbx/Api/Networking/BareMetalDhcpDns.hpp"
#include "gbx/Api/Networking/BareMetalNetif.hpp"
#include "gbx/Api/Networking/BareMetalTcpEngine.hpp"
#include "gbx/Api/Networking/Tls13Handshake.hpp"
#include "gbx/Environment/CompanionSyncService/OutboxDiskPersistence.hpp"
#include "gbx/Environment/CompanionSyncService/RssAiBackends.hpp"
#include "gbx/Environment/CompanionSyncService/SshDiagBackend.hpp"
#include "gbx/Environment/CompanionSyncService/TelegramMailBackends.hpp"
#include "gbx/Environment/NetworkManager/WifiNetworkController.hpp"
#include "gbx/Environment/NetworkManager/WifiProfileVault.hpp"

namespace
{

int g_netFail = 0;

void CheckNet(bool ok, const char* expr, int line) noexcept
{
    if (!ok)
    {
        static_cast<void>(std::fprintf(stderr, "FAIL net line %d: %s\n", line, expr));
        ++g_netFail;
    }
}

#define CHECK_NET(e) CheckNet((e), #e, __LINE__)

class SyncMemStore final : public gbx::environment::companion_sync_service::ISyncFileStore
{
public:
    gbx::foundation::Status WriteFileAtomic(std::string_view path,
                                            std::span<const std::uint8_t> bytes) noexcept override
    {
        if (bytes.size() > 8192U)
        {
            return gbx::foundation::StatusCode::BufferTooSmall;
        }
        for (auto& s : m_slots)
        {
            if (s.used && s.path.view() == path)
            {
                std::memcpy(s.buf.data(), bytes.data(), bytes.size());
                s.len = bytes.size();
                return gbx::foundation::StatusCode::Ok;
            }
        }
        for (auto& s : m_slots)
        {
            if (!s.used)
            {
                s.used = true;
                static_cast<void>(s.path.assign(path));
                std::memcpy(s.buf.data(), bytes.data(), bytes.size());
                s.len = bytes.size();
                return gbx::foundation::StatusCode::Ok;
            }
        }
        return gbx::foundation::StatusCode::QuotaExceeded;
    }
    gbx::foundation::Expected<std::size_t> ReadFile(std::string_view path,
                                                    std::span<std::uint8_t> dst) noexcept override
    {
        for (const auto& s : m_slots)
        {
            if (s.used && s.path.view() == path)
            {
                std::memcpy(dst.data(), s.buf.data(), s.len);
                return s.len;
            }
        }
        return gbx::foundation::unexpected(
            gbx::foundation::Status{gbx::foundation::StatusCode::NotFound});
    }
    struct Slot
    {
        gbx::foundation::StaticString<64U> path{};
        std::array<std::uint8_t, 8192U> buf{};
        std::size_t len{0U};
        bool used{false};
    };
    std::array<Slot, 4U> m_slots{};
};

void TestBareMetalTcpArpDhcp() noexcept
{
    using namespace gbx::api::networking;
    NetifConfig ncfg{};
    ncfg.localMac = MacAddress{{0x02, 0x47, 0x42, 0x58, 0x00, 0x01}};
    ncfg.localIp = Ipv4Address{10U, 0U, 0U, 2U};
    ncfg.gateway = Ipv4Address{10U, 0U, 0U, 1U};
    BareMetalNetif netif{ncfg};
    const ArpPacket arpReq{ArpPacket::kOpRequest,
                           MacAddress{{0xAA, 0, 0, 0, 0, 1}},
                           Ipv4Address{10U, 0U, 0U, 1U},
                           {},
                           Ipv4Address{10U, 0U, 0U, 2U}};
    std::array<std::uint8_t, 128U> buf{}, reply{};
    const auto arpLen = BareMetalNetif::EncodeArp(arpReq, buf);
    const auto ethReply = netif.HandleArpFrame({buf.data(), *arpLen}, 1000ULL, reply);
    MacAddress foundMac{};
    CHECK_NET(ethReply.has_value() && *ethReply > 0U &&
              netif.LookupArpEntry(Ipv4Address{10U, 0U, 0U, 1U}, 1000ULL, foundMac));

    BareMetalTcpConnection cli{}, srv{};
    std::array<std::uint8_t, 512U> cliRx{}, srvRx{}, seg1{}, seg2{};
    cli.AttachRxBuffer(cliRx);
    srv.AttachRxBuffer(srvRx);
    const Ipv4Address ipA{10U, 0U, 0U, 2U}, ipB{10U, 0U, 0U, 1U};
    srv.Listen(ipB, 8443U, 5000U);
    const auto syn = cli.InitiateConnect(ipA, 40000U, ipB, 8443U, 1000U, 10ULL, seg1);
    const auto synAck = srv.HandleSegment(ipA, ipB, {seg1.data(), *syn}, 12ULL, seg2);
    const auto ack = cli.HandleSegment(ipB, ipA, {seg2.data(), *synAck}, 14ULL, seg1);
    CHECK_NET(srv.HandleSegment(ipA, ipB, {seg1.data(), *ack}, 16ULL, seg2).has_value());
    CHECK_NET(cli.State() == TcpState::Established && srv.State() == TcpState::Established);
    const std::array<std::uint8_t, 4U> payload{'P', 'I', 'N', 'G'};
    const auto dat = cli.BuildDataSegment(payload, 20ULL, seg1);
    const auto dAck = srv.HandleSegment(ipA, ipB, {seg1.data(), *dat}, 22ULL, seg2);
    CHECK_NET(cli.HandleSegment(ipB, ipA, {seg2.data(), *dAck}, 24ULL, seg1).has_value());
    std::array<std::uint8_t, 8U> got{};
    CHECK_NET(srv.ReadAvailable(got) == 4U && got[0] == 'P' && got[3] == 'G');

    BareMetalDhcpClient dhcp{ncfg.localMac, 0x11223344U};
    std::array<std::uint8_t, 300U> dhcpBuf{};
    CHECK_NET(dhcp.BuildDiscover(dhcpBuf).has_value() && dhcp.State() == DhcpState::Selecting);
    std::array<std::uint8_t, 268U> offer{};
    offer[0] = 2U;
    offer[4] = 0x11U;
    offer[5] = 0x22U;
    offer[6] = 0x33U;
    offer[7] = 0x44U;
    offer[16] = 192U;
    offer[17] = 168U;
    offer[18] = 1U;
    offer[19] = 42U;
    offer[236] = 99U;
    offer[237] = 130U;
    offer[238] = 83U;
    offer[239] = 99U;
    const std::array<std::uint8_t, 16U> opts{53, 1,  2, 1,   4,   255, 255, 255,
                                             0,  54, 4, 192, 168, 1,   1,   255};
    std::memcpy(offer.data() + 240U, opts.data(), opts.size());
    CHECK_NET(dhcp.HandleServerPacket(offer, 100ULL).is_ok() &&
              dhcp.BuildRequest(dhcpBuf).has_value());
    offer[242] = 5U;
    CHECK_NET(dhcp.HandleServerPacket(offer, 110ULL).is_ok() && dhcp.State() == DhcpState::Bound);
}

void TestTls13HandshakeWifiVault() noexcept
{
    using namespace gbx::api::networking;
    using namespace gbx::environment::network_manager;
    // Minimal RFC 5280 DER X.509 v3 cert: validity 2020-01-01..2030-01-01, EC SPKI TLV.
    // clang-format off
    constexpr std::array<std::uint8_t, 82U> kTestCertDer = {
        0x30,0x50,0x30,0x43,0xA0,0x03,0x02,0x01,0x02,0x02,0x01,0x01,0x30,0x02,0x05,0x00,0x30,0x00,0x30,0x1E,0x17,0x0D,'2','0','0','1','0','1',
        '0','0','0','0','0','0','Z',0x17,0x0D,'3','0','0','1','0','1','0','0','0','0','0','0','Z',0x30,0x00,0x30,0x11,0x30,0x07,0x06,0x05,0x2B,
        0x81,0x04,0x00,0x0A,0x03,0x06,0x00,0x04,0x01,0x02,0x03,0x04,0x30,0x02,0x05,0x00,0x03,0x05,0x00,0xDE,0xAD,0xBE,0xEF};
    // clang-format on
    const auto pinHex = TlsPinValidator::ParsePin(
        "6ee980e7173cf25753d58cd1b2aefb1ba20b538d87326724e1c66cebf2817caa");
    const auto pinB64 = TlsPinValidator::ParsePin("bumA5xc88ldT1YzRsq77G6ILU42HMmck4cZs6/KBfKo=");
    CHECK_NET(pinHex.has_value() && pinB64.has_value() && *pinHex == *pinB64);
    TlsPinValidator pins{};
    CHECK_NET(
        pins.AddPin(gbx::api::security::Sha256Engine::Compute({kTestCertDer.data() + 52U, 19U}),
                    false, 1577836800ULL, 1893456000ULL)
            .is_ok());
    Tls13Handshake cHs{}, sHs{};
    TlsRecordSession cTls{}, sTls{}, srvHs{}, decHs{};
    std::array<std::uint8_t, 32U> cRnd{}, sRnd{}, cPrv{}, sPrv{}, sPub{}, sh{}, cHsSec{}, sHsSec{},
        master{};
    cPrv.fill(0x31U);
    sPrv.fill(0x73U);
    std::array<std::uint8_t, 256U> ch{}, hsStr{};
    std::array<std::uint8_t, 512U> flight{}, scratch{}, reasm{};
    std::array<std::uint8_t, 1280U> splitFl{};
    std::array<std::uint8_t, 128U> cf{};
    CHECK_NET(cHs.BuildClientHello("198.244.165.114", cRnd, cPrv, ch).value_or(0U) == 119U);
    const auto chLen = cHs.BuildClientHello("bridge.local", cRnd, cPrv, ch);
    const auto flLen = sHs.ServerProcessClientHello({ch.data(), *chLen}, sRnd, sPrv, kTestCertDer,
                                                    flight, scratch, sTls);
    CHECK_NET(chLen.has_value() && *chLen == 140U && flLen.has_value());
    const auto cfLen = cHs.ProcessServerFlight({flight.data(), *flLen}, pins, 1700000000ULL, true,
                                               false, scratch, reasm, cf, cTls);
    CHECK_NET(cfLen.has_value() && sHs.ServerVerifyClientFinished({cf.data(), *cfLen}).is_ok());
    std::array<std::uint8_t, 64U> tlsRec{}, tlsPt{};
    TlsContentType ct = TlsContentType::Invalid;
    const auto recLen = cTls.SealRecord(TlsContentType::ApplicationData,
                                        std::array<std::uint8_t, 4U>{'T', 'L', 'S', '!'}, tlsRec);
    CHECK_NET(sTls.OpenRecord({tlsRec.data(), *recLen}, ct, tlsPt).value_or(0U) == 4U &&
              tlsPt[0] == 'T');
    // Split 2-byte handshake header reassembly test (guards against 4U-reasmLen underflow).
    Tls13Transcript tr{};
    CHECK_NET(X25519Agreement::DerivePublicKey(sPrv, sPub).is_ok() &&
              X25519Agreement::ComputeSharedSecret(cPrv, sPub, sh).is_ok());
    tr.Update({ch.data() + 5U, *chLen - 5U});
    tr.Update({flight.data() + 5U, 90U});
    CHECK_NET(
        Tls13KeySchedule::DeriveHandshakeSecrets(sh, tr.DigestCurrent(), cHsSec, sHsSec, master)
            .is_ok() &&
        srvHs.Initialize(cHsSec, sHsSec, false).is_ok() &&
        decHs.Initialize(cHsSec, sHsSec, true).is_ok());
    std::size_t hsOff = 0U, flOff = 95U, fp = 95U, p = 0U;
    std::memcpy(splitFl.data(), flight.data(), 95U);
    while (fp < *flLen)
    {
        const std::size_t rl = gbx::foundation::read_big_endian_u16(flight.data() + fp + 3U) + 5U;
        hsOff +=
            decHs.OpenRecord({flight.data() + fp, rl}, ct, {hsStr.data() + hsOff, 256U - hsOff})
                .value_or(0U);
        fp += rl;
    }
    while (p < hsOff)
    {
        const std::size_t k = (p == 0U) ? 2U : ((hsOff - p < 4U) ? (hsOff - p) : 4U);
        flOff += srvHs
                     .SealRecord(TlsContentType::Handshake, {hsStr.data() + p, k},
                                 {splitFl.data() + flOff, splitFl.size() - flOff})
                     .value_or(0U);
        p += k;
    }
    CHECK_NET(cHs.BuildClientHello("bridge.local", cRnd, cPrv, ch).has_value() &&
              cHs.ProcessServerFlight({splitFl.data(), flOff}, pins, 1700000000ULL, true, false,
                                      scratch, reasm, cf, cTls)
                  .has_value());
}

void TestWifiVaultBurstController() noexcept
{
    using namespace gbx::api::networking;
    using namespace gbx::environment::network_manager;

    WifiProfileVault vault{};
    std::array<std::uint8_t, 32U> masterKey{};
    masterKey.fill(0x99U);
    std::array<std::uint8_t, 12U> vNonce{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    CHECK_NET(vault
                  .SaveEncryptedProfile(masterKey, "Home5G", WifiSecurityMode::Wpa3Sae,
                                        "super-secret-pass", vNonce, 200U, true)
                  .has_value());
    std::array<std::uint8_t, WifiProfileVault::kMaxCheckpointBytes> vEnv{};
    std::array<std::uint8_t, WifiProfileVault::kMaxSerializedBytes> vScr{};
    const auto vLen = vault.SaveCheckpoint(vEnv, vScr);
    WifiProfileVault restoredVault{};
    CHECK_NET(vLen.has_value() && restoredVault.RestoreCheckpoint({vEnv.data(), *vLen}).is_ok());
    std::array<char, 64U> plainPass{};
    const auto passLen = restoredVault.UnlockPassphrase(masterKey, "Home5G", plainPass);
    CHECK_NET((passLen.has_value() &&
               std::string_view{plainPass.data(), *passLen} == "super-secret-pass"));
    WifiScanEntry ap{};
    CHECK_NET(ap.ssid.assign("Home5G"));
    ap.rssi_dbm = -58;
    ap.channel = 6U;
    CHECK_NET(restoredVault.IngestScanEntry(ap).is_ok());
    WifiBurstFsm burstFsm{};
    BareMetalNetif netif{};
    WifiNetworkController netCtrl{burstFsm, restoredVault, netif, {1000ULL, 5000ULL, 1U}};
    netCtrl.ArmPeriodicBurst(0ULL);
    CHECK_NET(netCtrl.TickScheduler(1000ULL).is_ok());
    const auto cand = netCtrl.CompleteScanSelectProfile(1050ULL);
    DhcpLease lease{};
    lease.offeredIp = Ipv4Address{192U, 168U, 1U, 42U};
    lease.subnetMask = Ipv4Address{255U, 255U, 255U, 0U};
    CHECK_NET(cand.has_value() && netCtrl.ApplyDhcpLeaseConnected(lease, 1100ULL).is_ok());
    CHECK_NET(netCtrl.FinishSyncBurst(1500ULL).is_ok() && netCtrl.CompletedBurstCycles() == 1U);
}

void TestMailSmtpOutboxCbor(gbx::environment::companion_sync_service::OfflineOutboxStore& outbox,
                            std::uint64_t mailId) noexcept
{
    using namespace gbx::environment::companion_sync_service;
    std::array<char, 256U> smtpBuf{};
    const std::string_view nulSubj{"Bad\0Subj", 8U};
    CHECK_NET(!MailSyncBackend::FormatSmtpEnvelope("me@x", "a@b.c", "Hi\nBcc:evil", "ok", smtpBuf)
                   .has_value());
    CHECK_NET(
        !MailSyncBackend::FormatSmtpEnvelope("me@x", "a@b.c", nulSubj, "ok", smtpBuf).has_value());
    const auto sLen =
        MailSyncBackend::FormatSmtpEnvelope("me@x", "a@b.c", "Safe", ".lead\r\n.\r\nTAIL", smtpBuf);
    CHECK_NET(sLen.has_value());
    const std::string_view smtpView{smtpBuf.data(), *sLen};
    CHECK_NET(smtpView.find("..lead\r\n..\r\nTAIL\r\n.\r\n") != std::string_view::npos);
    const OutboxEntry* mailEntry = outbox.FindById(mailId);
    CHECK_NET(mailEntry != nullptr);
    gbx::api::companion::CborReader cr{mailEntry->PayloadSpan()};
    const auto mapLen = cr.ReadMapHeader();
    CHECK_NET(mapLen.has_value() && *mapLen == 5U);
    bool sawAcct = false;
    bool sawSubj = false;
    for (std::size_t i = 0U; mapLen.has_value() && i < *mapLen; ++i)
    {
        const auto k = cr.ReadText();
        CHECK_NET(k.has_value());
        if (k.has_value() && *k == "account_id")
        {
            const auto v = cr.ReadUInt();
            CHECK_NET(v.has_value() && *v == 7ULL);
            sawAcct = true;
        }
        else if (k.has_value() && *k == "subject")
        {
            const auto v = cr.ReadText();
            CHECK_NET(v.has_value() && *v == "Subj");
            sawSubj = true;
        }
        else
        {
            CHECK_NET(cr.ReadText().has_value());
        }
    }
    CHECK_NET(sawAcct && sawSubj);
}

void TestCompanionOutboxRssAi() noexcept
{
    using namespace gbx::environment::companion_sync_service;
    SyncMemStore disk{};
    OfflineOutboxStore outbox{};
    CHECK_NET(
        TelegramSyncBackend::QueueOfflineSend(outbox, 42ULL, "Hi TG", "m-1", 100ULL).has_value());
    const auto mailId =
        MailSyncBackend::QueueOfflineDraft(outbox, 7U, "a@b.c", "Subj", "Body", 110ULL);
    CHECK_NET(mailId.has_value());
    TestMailSmtpOutboxCbor(outbox, *mailId);
    OutboxDiskPersistence persist{disk};
    std::array<std::uint8_t, OfflineOutboxStore::kMaxCheckpointBytes> oEnv{};
    std::array<std::uint8_t, OfflineOutboxStore::kMaxSerializedPayloadBytes> oScr{};
    CHECK_NET(persist.SaveOutbox(outbox, oEnv, oScr).is_ok());
    OfflineOutboxStore reloaded{};
    CHECK_NET(persist.LoadOutbox(reloaded, oEnv).is_ok() && reloaded.Count() == 2U);

    std::array<char, 128U> plainHtml{};
    const auto hLen = MailSyncBackend::HtmlToPlainText(
        "<style>body{}</style><p>Hello &amp; <b>Gearbox6</b></p><br>Done!", plainHtml);
    CHECK_NET((hLen.has_value() &&
               std::string_view{plainHtml.data(), *hLen} == "Hello & Gearbox6\nDone!"));

    std::array<ParsedRssArticle, 4U> arts{};
    const auto rCnt = RssSyncBackend::ParseFeedXml(
        "<rss><channel><item><title><![CDATA[Gbx OS]]></title><link>https://x/1</link>"
        "<description><p>Fast &amp; tiny</p></description></item></channel></rss>",
        arts);
    CHECK_NET(rCnt.has_value() && *rCnt == 1U && arts[0].title.view() == "Gbx OS" &&
              arts[0].summary.view() == "Fast & tiny");
    std::array<OpmlSubscription, 2U> opmlIn{}, opmlOut{};
    CHECK_NET(opmlIn[0].title.assign("News") && opmlIn[0].xmlUrl.assign("https://x/rss"));
    std::array<char, 256U> opmlXml{};
    const auto oLen = RssSyncBackend::ExportOpml({opmlIn.data(), 1U}, opmlXml);
    const auto imp = RssSyncBackend::ImportOpml({opmlXml.data(), *oLen}, opmlOut);
    CHECK_NET(imp.has_value() && *imp == 1U && opmlOut[0].xmlUrl.view() == "https://x/rss");

    AiSyncBackend ai{}, aiLoaded{};
    ai.BeginStream(7ULL, "status?");
    gbx::api::companion::AiChunkMessage c0{7ULL, 0U, false, {}}, c1{7ULL, 1U, true, {}};
    CHECK_NET(c0.tokenText.assign("All ") && c1.tokenText.assign("nominal."));
    CHECK_NET(ai.IngestStreamChunk(c0).is_ok() && ai.IngestStreamChunk(c1).is_ok());
    CHECK_NET(ai.IsStreamComplete() && ai.CurrentReply() == "All nominal.");
    CHECK_NET(ai.SaveHistory(disk, oEnv, oScr).is_ok() && aiLoaded.LoadHistory(disk, oEnv).is_ok());
    CHECK_NET(aiLoaded.History().size() == 2U);
}

void TestSshVaultDiag() noexcept
{
    using namespace gbx::environment::companion_sync_service;
    struct MockVault final : public ISshVaultKeyProvider
    {
        gbx::foundation::Status
        LoadEd25519PublicKey(std::string_view, std::span<std::uint8_t, 32U> out) noexcept override
        {
            std::memset(out.data(), 0x21, out.size());
            return gbx::foundation::StatusCode::Ok;
        }
        gbx::foundation::Status SignChallenge(std::string_view, std::span<const std::uint8_t>,
                                              std::span<std::uint8_t, 64U> sig) noexcept override
        {
            std::memset(sig.data(), 0x55, sig.size());
            return gbx::foundation::StatusCode::Ok;
        }
    } vault{};
    SshClientTransport ssh{};
    std::array<std::uint8_t, 32U> sPriv{}, srvPub{};
    sPriv.fill(0x13U);
    srvPub.fill(0x27U);
    std::array<std::uint8_t, 320U> pkt{};
    CHECK_NET(ssh.AcceptServerBanner("SSH-2.0-OpenSSH_9.6\r\n").is_ok());
    CHECK_NET(ssh.BuildKexInitPacket(sPriv, pkt).has_value());
    CHECK_NET(ssh.CompleteKexServerReply(srvPub, sPriv).is_ok());
    const auto authLen = ssh.BuildVaultPublicKeyAuthPacket("ops", "id_ed25519", vault, pkt);
    CHECK_NET(authLen.has_value() && ssh.State() == SshTransportState::AuthPending);
    CHECK_NET(SshClientTransport::DecodeBinaryPacket({pkt.data(), *authLen}).has_value());
    const std::array<std::uint8_t, 3U> chBytes{'l', 's', '\n'};
    CHECK_NET(!ssh.BuildChannelDataPacket(0U, chBytes, pkt).has_value());

    std::array<std::uint8_t, 64U> replyPkt{};
    const std::array<std::uint8_t, 1U> failPayload{SshClientTransport::kMsgUserAuthFailure};
    const auto failLen = SshClientTransport::EncodeBinaryPacket(failPayload, replyPkt);
    CHECK_NET(failLen.has_value() && ssh.AcceptUserAuthReply({replyPkt.data(), *failLen}).code() ==
                                         gbx::foundation::StatusCode::AuthenticationFailed);
    CHECK_NET(ssh.State() == SshTransportState::KexInit &&
              !ssh.BuildChannelDataPacket(0U, chBytes, pkt).has_value());

    CHECK_NET(ssh.BuildVaultPublicKeyAuthPacket("ops", "id_ed25519", vault, pkt).has_value());
    const std::array<std::uint8_t, 1U> okPayload{SshClientTransport::kMsgUserAuthSuccess};
    const auto okLen = SshClientTransport::EncodeBinaryPacket(okPayload, replyPkt);
    CHECK_NET(okLen.has_value() && ssh.AcceptUserAuthReply({replyPkt.data(), *okLen}).is_ok() &&
              ssh.State() == SshTransportState::Authenticated);
    CHECK_NET(ssh.BuildChannelDataPacket(0U, chBytes, pkt).has_value() &&
              ssh.State() == SshTransportState::ChannelOpen);

    std::array<std::uint8_t, 64U> icmp{};
    const auto pLen = NetworkDiagnostics::BuildPingRequest(0x1234U, 1U, 5000ULL, icmp);
    CHECK_NET(pLen.has_value());
    icmp[0] = icmp[2] = icmp[3] = 0U;
    const std::uint16_t csum =
        gbx::api::networking::BareMetalNetif::ComputeInternetChecksum({icmp.data(), *pLen});
    icmp[2] = static_cast<std::uint8_t>(csum >> 8U);
    icmp[3] = static_cast<std::uint8_t>(csum & 0xFFU);
    const auto pRes = NetworkDiagnostics::EvaluatePingReply({icmp.data(), *pLen}, 0x1234U, 5042ULL);
    CHECK_NET(pRes.has_value() && pRes->matched && pRes->rttMs == 42ULL);
}
} // namespace

int RunStage3NetCompanionTests() noexcept
{
    TestBareMetalTcpArpDhcp();
    TestTls13HandshakeWifiVault();
    TestWifiVaultBurstController();
    TestCompanionOutboxRssAi();
    TestSshVaultDiag();
    return g_netFail;
}
