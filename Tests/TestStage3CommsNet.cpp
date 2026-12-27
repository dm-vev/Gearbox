/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan+UBSan Suite
 * Module: TestStage3Comms
 * File:   TestStage3CommsNet.cpp
 *
 * Host verification tests for bare-metal TCP/IP, TLS 1.3 ECDSA-P256, Wi-Fi vault,
 * and CompanionSync.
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
#include "gbx/Api/Security/EcdsaP256.hpp"
#include "gbx/Environment/CompanionSyncService/OutboxDiskPersistence.hpp"
#include "gbx/Environment/CompanionSyncService/RssAiBackends.hpp"
#include "gbx/Environment/CompanionSyncService/SshDiagBackend.hpp"
#include "gbx/Environment/CompanionSyncService/TelegramMailBackends.hpp"
#include "gbx/Environment/NetworkManager/WifiNetworkController.hpp"
#include "gbx/Environment/NetworkManager/WifiProfileVault.hpp"

namespace
{
using namespace gbx::api::networking;
using namespace gbx::api::security;
using namespace gbx::environment::companion_sync_service;
using namespace gbx::environment::network_manager;
using namespace gbx::foundation;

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

class SyncMemStore final : public ISyncFileStore
{
public:
    Status WriteFileAtomic(std::string_view p, std::span<const std::uint8_t> b) noexcept override
    {
        if (b.size() > 8192U)
        {
            return StatusCode::BufferTooSmall;
        }
        Slot* dst = nullptr;
        for (auto& s : m_slots)
        {
            if (s.used && s.path.view() == p)
            {
                dst = &s;
                break;
            }
            if (!s.used && dst == nullptr)
            {
                dst = &s;
            }
        }
        if (dst == nullptr)
        {
            return StatusCode::QuotaExceeded;
        }
        dst->used = true;
        static_cast<void>(dst->path.assign(p));
        std::memcpy(dst->buf.data(), b.data(), b.size());
        dst->len = b.size();
        return StatusCode::Ok;
    }
    Expected<std::size_t> ReadFile(std::string_view p, std::span<std::uint8_t> d) noexcept override
    {
        for (const auto& s : m_slots)
        {
            if (s.used && s.path.view() == p)
            {
                std::memcpy(d.data(), s.buf.data(), s.len);
                return s.len;
            }
        }
        return unexpected(Status{StatusCode::NotFound});
    }
    struct Slot
    {
        StaticString<64U> path{};
        std::array<std::uint8_t, 8192U> buf{};
        std::size_t len{0U};
        bool used{false};
    };
    std::array<Slot, 4U> m_slots{};
};

void TestBareMetalTcpArpDhcp() noexcept
{
    NetifConfig nc{};
    nc.localMac = MacAddress{{0x02, 0x47, 0x42, 0x58, 0x00, 0x01}};
    nc.localIp = Ipv4Address{10U, 0U, 0U, 2U};
    nc.gateway = Ipv4Address{10U, 0U, 0U, 1U};
    BareMetalNetif netif{nc};
    const ArpPacket req{
        ArpPacket::kOpRequest, MacAddress{{0xAA, 0, 0, 0, 0, 1}}, nc.gateway, {}, nc.localIp};
    std::array<std::uint8_t, 128U> buf{}, reply{};
    const auto arpLen = BareMetalNetif::EncodeArp(req, buf);
    MacAddress mac{};
    CHECK_NET(netif.HandleArpFrame({buf.data(), *arpLen}, 1000ULL, reply).value_or(0U) > 0U &&
              netif.LookupArpEntry(nc.gateway, 1000ULL, mac));
    BareMetalTcpConnection cli{}, srv{};
    std::array<std::uint8_t, 512U> cRx{}, sRx{}, s1{}, s2{};
    cli.AttachRxBuffer(cRx);
    srv.AttachRxBuffer(sRx);
    srv.Listen(nc.gateway, 8443U, 5000U);
    const auto syn = cli.InitiateConnect(nc.localIp, 40000U, nc.gateway, 8443U, 1000U, 10ULL, s1);
    const auto sa = srv.HandleSegment(nc.localIp, nc.gateway, {s1.data(), *syn}, 12ULL, s2);
    const auto ak = cli.HandleSegment(nc.gateway, nc.localIp, {s2.data(), *sa}, 14ULL, s1);
    const auto ok3 = srv.HandleSegment(nc.localIp, nc.gateway, {s1.data(), *ak}, 16ULL, s2);
    CHECK_NET(ok3 && cli.State() == TcpState::Established && srv.State() == TcpState::Established);
    const auto dt = cli.BuildDataSegment(std::array<std::uint8_t, 4U>{'P', 'I', 'N', 'G'}, 20U, s1);
    const auto dA = srv.HandleSegment(nc.localIp, nc.gateway, {s1.data(), *dt}, 22ULL, s2);
    std::array<std::uint8_t, 8U> got{};
    CHECK_NET(cli.HandleSegment(nc.gateway, nc.localIp, {s2.data(), *dA}, 24ULL, s1) &&
              srv.ReadAvailable(got) == 4U && got[0] == 'P' && got[3] == 'G');
    BareMetalDhcpClient dhcp{nc.localMac, 0x11223344U};
    std::array<std::uint8_t, 300U> dBuf{}, offer{2, 0, 0, 0, 0x11, 0x22, 0x33, 0x44};
    const std::array<std::uint8_t, 20U> o2{99,  130, 83, 99, 53, 1,   2,   1, 4, 255,
                                           255, 255, 0,  54, 4,  192, 168, 1, 1, 255};
    std::memcpy(offer.data() + 236U, o2.data(), o2.size());
    offer[16] = 192U, offer[17] = 168U, offer[18] = 1U, offer[19] = 42U;
    const std::span<const std::uint8_t> op{offer.data(), 268U};
    CHECK_NET(dhcp.BuildDiscover(dBuf) && dhcp.State() == DhcpState::Selecting &&
              dhcp.HandleServerPacket(op, 100ULL).is_ok() && dhcp.BuildRequest(dBuf));
    offer[242] = 5U;
    CHECK_NET(dhcp.HandleServerPacket(op, 110ULL).is_ok() && dhcp.State() == DhcpState::Bound);
}

std::size_t SealSignedFlight(std::span<const std::uint8_t> ch, std::span<const std::uint8_t> fl,
                             std::span<const std::uint8_t, 32U> cPrv,
                             std::span<const std::uint8_t, 32U> sPrv, bool flipCv, bool split2,
                             std::span<std::uint8_t> outFl) noexcept
{
    std::array<std::uint8_t, 32U> sPub{}, sh{}, cHs{}, sHs{}, m{};
    CHECK_NET(X25519Agreement::DerivePublicKey(sPrv, sPub).is_ok() &&
              X25519Agreement::ComputeSharedSecret(cPrv, sPub, sh).is_ok());
    Tls13Transcript tr{};
    tr.Update(ch.subspan(5U));
    tr.Update(fl.subspan(5U, 90U));
    TlsRecordSession srvHs{}, decHs{};
    CHECK_NET(
        Tls13KeySchedule::DeriveHandshakeSecrets(sh, tr.DigestCurrent(), cHs, sHs, m).is_ok() &&
        srvHs.Initialize(cHs, sHs, false).is_ok() && decHs.Initialize(cHs, sHs, true).is_ok());
    std::array<std::uint8_t, 512U> hs{};
    std::size_t hsOff = 0U, fp = 95U, flOff = 95U, o = 0U;
    TlsContentType ct = TlsContentType::Invalid;
    while (fp < fl.size())
    {
        const std::size_t rl = read_big_endian_u16(fl.data() + fp + 3U) + 5U;
        hsOff += decHs.OpenRecord(fl.subspan(fp, rl), ct, {hs.data() + hsOff, 512U - hsOff})
                     .value_or(0U);
        fp += rl;
    }
    const std::size_t eeL = 4U + tls13_wire::ReadU24(hs.data() + 1U);
    const std::size_t pre = eeL + 4U + tls13_wire::ReadU24(hs.data() + eeL + 1U);
    tr.Update({hs.data(), pre});
    std::array<std::uint8_t, 130U> cvIn{};
    cvIn.fill(0x20U);
    std::memcpy(cvIn.data() + 64U, "TLS 1.3, server CertificateVerify", 34U);
    const auto th = tr.DigestCurrent();
    std::memcpy(cvIn.data() + 98U, th.data(), 32U);
    const p256::Fe privD{0x120F6721U, 0x7B8A622BU, 0x36E89B12U, 0x4E50C3DBU,
                         0x67B1D693U, 0x6B5C2157U, 0x45BA7516U, 0xC9AFA9D8U};
    const p256::Fe kN{0x843ACDA8U, 0x4DC4AB2FU, 0xB9AFF406U, 0xF3E900DBU,
                      0x00112233U, 0x44556677U, 0x8899AABBU, 0x11223344U};
    std::array<std::uint8_t, 72U> derSig{};
    const std::size_t sigL = SignEcdsaP256WithNonce(privD, kN, Sha256Engine::Compute(cvIn), derSig);
    derSig[sigL - 1U] ^= flipCv ? 0x01U : 0x00U;
    std::size_t p = pre;
    hs[p++] = Tls13Handshake::kMsgCertificateVerify;
    tls13_wire::WriteU24(hs.data() + p, 4U + sigL);
    write_big_endian_u16(hs.data() + p + 3U, Tls13Handshake::kSigEcdsaSecp256r1Sha256);
    write_big_endian_u16(hs.data() + p + 5U, static_cast<std::uint16_t>(sigL));
    std::memcpy(hs.data() + p + 7U, derSig.data(), sigL);
    p += 7U + sigL;
    tr.Update({hs.data() + pre, p - pre});
    std::array<std::uint8_t, 36U> sf{Tls13Handshake::kMsgFinished, 0U, 0U, 32U};
    const std::span<std::uint8_t, 32U> vd{sf.data() + 4U, 32U};
    CHECK_NET(Tls13KeySchedule::ComputeFinishedVerifyData(sHs, tr.DigestCurrent(), vd).is_ok());
    std::memcpy(hs.data() + p, sf.data(), sf.size());
    p += sf.size();
    std::memcpy(outFl.data(), fl.data(), 95U);
    while (o < p)
    {
        const std::size_t k = split2 ? ((o == 0U) ? 2U : ((p - o < 4U) ? (p - o) : 4U)) : p;
        flOff +=
            srvHs.SealRecord(TlsContentType::Handshake, {hs.data() + o, k}, outFl.subspan(flOff))
                .value_or(0U);
        o += k;
    }
    return flOff;
}

void TestTls13HandshakeWifiVault() noexcept
{
    // clang-format off
    constexpr std::array<std::uint8_t, 156U> kCert = {
        0x30,0x81,0x99,0x30,0x81,0x8B,0xA0,0x03,0x02,0x01,0x02,0x02,0x01,0x01,0x30,0x02,0x05,0x00,0x30,0x00,
        0x30,0x1E,0x17,0x0D,0x32,0x30,0x30,0x31,0x30,0x31,0x30,0x30,0x30,0x30,0x30,0x30,0x5A,0x17,0x0D,0x33,
        0x30,0x30,0x31,0x30,0x31,0x30,0x30,0x30,0x30,0x30,0x30,0x5A,0x30,0x00,0x30,0x59,0x30,0x13,0x06,0x07,
        0x2A,0x86,0x48,0xCE,0x3D,0x02,0x01,0x06,0x08,0x2A,0x86,0x48,0xCE,0x3D,0x03,0x01,0x07,0x03,0x42,0x00,
        0x04,0x60,0xFE,0xD4,0xBA,0x25,0x5A,0x9D,0x31,0xC9,0x61,0xEB,0x74,0xC6,0x35,0x6D,0x68,0xC0,0x49,0xB8,
        0x92,0x3B,0x61,0xFA,0x6C,0xE6,0x69,0x62,0x2E,0x60,0xF2,0x9F,0xB6,0x79,0x03,0xFE,0x10,0x08,0xB8,0xBC,
        0x99,0xA4,0x1A,0xE9,0xE9,0x56,0x28,0xBC,0x64,0xF2,0xF1,0xB2,0x0C,0x2D,0x7E,0x9F,0x51,0x77,0xA3,0xC2,
        0x94,0xD4,0x46,0x22,0x99,0x30,0x02,0x05,0x00,0x03,0x05,0x00,0xDE,0xAD,0xBE,0xEF};
    constexpr std::array<std::uint8_t, 32U> kRfcHash = {
        0xAF,0x2B,0xDB,0xE1,0xAA,0x9B,0x6E,0xC1,0xE2,0xAD,0xE1,0xD6,0x94,0xF4,0x1F,0xC7,
        0x1A,0x83,0x1D,0x02,0x68,0xE9,0x89,0x15,0x62,0x11,0x3D,0x8A,0x62,0xAD,0xD1,0xBF};
    constexpr std::array<std::uint8_t, 72U> kRfcSig = {
        0x30,0x46,0x02,0x21,0x00,0xEF,0xD4,0x8B,0x2A,0xAC,0xB6,0xA8,0xFD,0x11,0x40,0xDD,0x9C,0xD4,
        0x5E,0x81,0xD6,0x9D,0x2C,0x87,0x7B,0x56,0xAA,0xF9,0x91,0xC3,0x4D,0x0E,0xA8,0x4E,0xAF,0x37,
        0x16,0x02,0x21,0x00,0xF7,0xCB,0x1C,0x94,0x2D,0x65,0x7C,0x41,0xD4,0x36,0xC7,0xA1,0xB6,0xE2,
        0x9F,0x65,0xF3,0xE9,0x00,0xDB,0xB9,0xAF,0xF4,0x06,0x4D,0xC4,0xAB,0x2F,0x84,0x3A,0xCD,0xA8};
    // clang-format on
    std::array<std::uint8_t, 65U> pub65{};
    auto badSig = kRfcSig;
    badSig[10U] ^= 0x01U;
    auto badHash = kRfcHash;
    badHash[0U] ^= 0x80U;
    std::array<std::uint8_t, 73U> trail{};
    std::memcpy(trail.data(), kRfcSig.data(), kRfcSig.size());
    CHECK_NET(ExtractP256SpkiPublicKey({kCert.data() + 54U, 91U}, pub65) &&
              VerifyEcdsaP256Sha256(pub65, kRfcHash, kRfcSig) &&
              !VerifyEcdsaP256Sha256(pub65, kRfcHash, badSig) &&
              !VerifyEcdsaP256Sha256(pub65, badHash, kRfcSig) &&
              !VerifyEcdsaP256Sha256(pub65, kRfcHash, trail));
    const auto pHex = TlsPinValidator::ParsePin(
        "6ee980e7173cf25753d58cd1b2aefb1ba20b538d87326724e1c66cebf2817caa");
    const auto pB64 = TlsPinValidator::ParsePin("bumA5xc88ldT1YzRsq77G6ILU42HMmck4cZs6/KBfKo=");
    TlsPinValidator pins{};
    CHECK_NET(pHex.has_value() && pB64.has_value() && *pHex == *pB64 &&
              pins.AddPin(Sha256Engine::Compute({kCert.data() + 54U, 91U}), false, 1577836800ULL,
                          1893456000ULL)
                  .is_ok());
    Tls13Handshake cHs{}, sHs{};
    TlsRecordSession cTls{}, sTls{};
    std::array<std::uint8_t, 32U> cRnd{}, sRnd{}, cPrv{}, sPrv{};
    cPrv.fill(0x31U);
    sPrv.fill(0x73U);
    std::array<std::uint8_t, 256U> ch{};
    std::array<std::uint8_t, 512U> fl{}, scr{}, reasm{};
    std::array<std::uint8_t, 2048U> fBuf{};
    std::array<std::uint8_t, 128U> cf{};
    CHECK_NET(cHs.BuildClientHello("198.244.165.114", cRnd, cPrv, ch).value_or(0U) == 119U);
    const auto chL = cHs.BuildClientHello("bridge.local", cRnd, cPrv, ch);
    const auto flL =
        sHs.ServerProcessClientHello({ch.data(), *chL}, sRnd, sPrv, kCert, fl, scr, sTls);
    auto run = [&](std::span<const std::uint8_t> sf)
    {
        return cHs.BuildClientHello("bridge.local", cRnd, cPrv, ch) &&
               cHs.ProcessServerFlight(sf, pins, 1700000000ULL, true, false, scr, reasm, cf, cTls);
    };
    CHECK_NET(chL && *chL == 140U && flL && !run({fl.data(), *flL}));
    const std::span<const std::uint8_t> chS{ch.data(), *chL}, flS{fl.data(), *flL};
    CHECK_NET(run({fBuf.data(), SealSignedFlight(chS, flS, cPrv, sPrv, false, false, fBuf)}) &&
              !run({fBuf.data(), SealSignedFlight(chS, flS, cPrv, sPrv, true, false, fBuf)}) &&
              run({fBuf.data(), SealSignedFlight(chS, flS, cPrv, sPrv, false, true, fBuf)}));
}

void TestWifiVaultBurstController() noexcept
{
    WifiProfileVault vault{}, restored{};
    std::array<std::uint8_t, 32U> mk{};
    mk.fill(0x99U);
    const std::array<std::uint8_t, 12U> vn{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    CHECK_NET(vault
                  .SaveEncryptedProfile(mk, "Home5G", WifiSecurityMode::Wpa3Sae,
                                        "super-secret-pass", vn, 200U, true)
                  .has_value());
    std::array<std::uint8_t, WifiProfileVault::kMaxCheckpointBytes> vEnv{};
    std::array<std::uint8_t, WifiProfileVault::kMaxSerializedBytes> vScr{};
    const auto vLen = vault.SaveCheckpoint(vEnv, vScr);
    std::array<char, 64U> plain{};
    CHECK_NET(vLen.has_value() && restored.RestoreCheckpoint({vEnv.data(), *vLen}).is_ok());
    const auto pLen = restored.UnlockPassphrase(mk, "Home5G", plain);
    WifiScanEntry ap{};
    ap.rssi_dbm = -58;
    ap.channel = 6U;
    CHECK_NET((pLen.has_value() && std::string_view{plain.data(), *pLen} == "super-secret-pass") &&
              ap.ssid.assign("Home5G") && restored.IngestScanEntry(ap).is_ok());
    WifiBurstFsm fsm{};
    BareMetalNetif netif{};
    WifiNetworkController ctrl{fsm, restored, netif, {1000ULL, 5000ULL, 1U}};
    ctrl.ArmPeriodicBurst(0ULL);
    CHECK_NET(ctrl.TickScheduler(1000ULL).is_ok());
    DhcpLease lease{};
    lease.offeredIp = Ipv4Address{192U, 168U, 1U, 42U};
    lease.subnetMask = Ipv4Address{255U, 255U, 255U, 0U};
    CHECK_NET(ctrl.CompleteScanSelectProfile(1050ULL).has_value() &&
              ctrl.ApplyDhcpLeaseConnected(lease, 1100ULL).is_ok() &&
              ctrl.FinishSyncBurst(1500ULL).is_ok() && ctrl.CompletedBurstCycles() == 1U);
}

void TestMailSmtpOutboxCbor(OfflineOutboxStore& outbox, std::uint64_t mailId) noexcept
{
    std::array<char, 256U> sb{};
    const std::string_view ns{"Bad\0Subj", 8U};
    CHECK_NET(!MailSyncBackend::FormatSmtpEnvelope("me@x", "a@b.c", "Hi\nBcc:x", "ok", sb) &&
              !MailSyncBackend::FormatSmtpEnvelope("me@x", "a@b.c", ns, "ok", sb));
    const auto sL =
        MailSyncBackend::FormatSmtpEnvelope("me@x", "a@b.c", "Safe", ".lead\r\n.\r\nTAIL", sb);
    const std::string_view sv = sL ? std::string_view{sb.data(), *sL} : std::string_view{};
    CHECK_NET(sL.has_value() && sv.find("..lead\r\n..\r\nTAIL\r\n.\r\n") != std::string_view::npos);
    const OutboxEntry* me = outbox.FindById(mailId);
    CHECK_NET(me != nullptr);
    gbx::api::companion::CborReader cr{me->PayloadSpan()};
    const auto ml = cr.ReadMapHeader();
    CHECK_NET(ml.has_value() && *ml == 5U);
    bool sawA = false, sawS = false;
    for (std::size_t i = 0U; ml.has_value() && i < *ml; ++i)
    {
        const auto k = cr.ReadText();
        if (k && *k == "account_id")
        {
            sawA = (cr.ReadUInt().value_or(0ULL) == 7ULL);
        }
        else if (k && *k == "subject")
        {
            sawS = (cr.ReadText().value_or("") == "Subj");
        }
        else
        {
            CHECK_NET(k.has_value() && cr.ReadText().has_value());
        }
    }
    CHECK_NET(sawA && sawS);
}

void TestCompanionOutboxRssAi() noexcept
{
    SyncMemStore disk{};
    OfflineOutboxStore outbox{}, reloaded{};
    CHECK_NET(!!TelegramSyncBackend::QueueOfflineSend(outbox, 42ULL, "Hi TG", "m-1", 100ULL));
    const auto mailId =
        MailSyncBackend::QueueOfflineDraft(outbox, 7U, "a@b.c", "Subj", "Body", 110ULL);
    CHECK_NET(mailId.has_value());
    TestMailSmtpOutboxCbor(outbox, *mailId);
    OutboxDiskPersistence persist{disk};
    std::array<std::uint8_t, OfflineOutboxStore::kMaxCheckpointBytes> oEnv{};
    std::array<std::uint8_t, OfflineOutboxStore::kMaxSerializedPayloadBytes> oScr{};
    std::array<char, 128U> html{};
    const auto hL = MailSyncBackend::HtmlToPlainText(
        "<style>body{}</style><p>Hello &amp; <b>Gearbox6</b></p><br>Done!", html);
    CHECK_NET(persist.SaveOutbox(outbox, oEnv, oScr).is_ok() &&
              persist.LoadOutbox(reloaded, oEnv).is_ok() && reloaded.Count() == 2U &&
              (hL && std::string_view{html.data(), *hL} == "Hello & Gearbox6\nDone!"));
    std::array<ParsedRssArticle, 4U> arts{};
    const auto rC = RssSyncBackend::ParseFeedXml(
        "<rss><channel><item><title><![CDATA[Gbx OS]]></title><link>https://x/1</link>"
        "<description><p>Fast &amp; tiny</p></description></item></channel></rss>",
        arts);
    std::array<OpmlSubscription, 2U> opIn{}, opOut{};
    std::array<char, 256U> opXml{};
    CHECK_NET(rC && *rC == 1U && arts[0].title.view() == "Gbx OS" &&
              arts[0].summary.view() == "Fast & tiny" && opIn[0].title.assign("News") &&
              opIn[0].xmlUrl.assign("https://x/rss"));
    const auto oL = RssSyncBackend::ExportOpml({opIn.data(), 1U}, opXml);
    const auto imp = RssSyncBackend::ImportOpml({opXml.data(), *oL}, opOut);
    CHECK_NET(imp && *imp == 1U && opOut[0].xmlUrl.view() == "https://x/rss");
    AiSyncBackend ai{}, aiL{};
    ai.BeginStream(7ULL, "status?");
    gbx::api::companion::AiChunkMessage c0{7ULL, 0U, false, {}}, c1{7ULL, 1U, true, {}};
    CHECK_NET(c0.tokenText.assign("All ") && c1.tokenText.assign("nominal.") &&
              ai.IngestStreamChunk(c0).is_ok() && ai.IngestStreamChunk(c1).is_ok() &&
              ai.IsStreamComplete() && ai.CurrentReply() == "All nominal." &&
              ai.SaveHistory(disk, oEnv, oScr).is_ok() && aiL.LoadHistory(disk, oEnv).is_ok() &&
              aiL.History().size() == 2U);
}

void TestSshVaultDiag() noexcept
{
    struct MockVault final : public ISshVaultKeyProvider
    {
        Status LoadEd25519PublicKey(std::string_view,
                                    std::span<std::uint8_t, 32U> o) noexcept override
        {
            std::memset(o.data(), 0x21, o.size());
            return StatusCode::Ok;
        }
        Status SignChallenge(std::string_view, std::span<const std::uint8_t>,
                             std::span<std::uint8_t, 64U> s) noexcept override
        {
            std::memset(s.data(), 0x55, s.size());
            return StatusCode::Ok;
        }
    } vault{};
    SshClientTransport ssh{};
    std::array<std::uint8_t, 32U> sPrv{}, sPub{};
    sPrv.fill(0x13U);
    sPub.fill(0x27U);
    std::array<std::uint8_t, 320U> pkt{};
    std::array<std::uint8_t, 64U> rPkt{}, icmp{};
    const std::array<std::uint8_t, 3U> chB{'l', 's', '\n'};
    CHECK_NET(ssh.AcceptServerBanner("SSH-2.0-OpenSSH_9.6\r\n").is_ok() &&
              ssh.BuildKexInitPacket(sPrv, pkt).has_value() &&
              ssh.CompleteKexServerReply(sPub, sPrv).is_ok());
    const auto aL = ssh.BuildVaultPublicKeyAuthPacket("ops", "id_ed25519", vault, pkt);
    const std::array<std::uint8_t, 1U> fP{SshClientTransport::kMsgUserAuthFailure};
    const auto fL = SshClientTransport::EncodeBinaryPacket(fP, rPkt);
    CHECK_NET(aL && ssh.State() == SshTransportState::AuthPending &&
              SshClientTransport::DecodeBinaryPacket({pkt.data(), *aL}).has_value() &&
              !ssh.BuildChannelDataPacket(0U, chB, pkt).has_value() && fL &&
              ssh.AcceptUserAuthReply({rPkt.data(), *fL}).code() ==
                  StatusCode::AuthenticationFailed &&
              ssh.State() == SshTransportState::KexInit &&
              !ssh.BuildChannelDataPacket(0U, chB, pkt).has_value() &&
              ssh.BuildVaultPublicKeyAuthPacket("ops", "id_ed25519", vault, pkt).has_value());
    const auto pL = NetworkDiagnostics::BuildPingRequest(0x1234U, 1U, 5000ULL, icmp);
    const std::array<std::uint8_t, 1U> oP{SshClientTransport::kMsgUserAuthSuccess};
    const auto oL = SshClientTransport::EncodeBinaryPacket(oP, rPkt);
    CHECK_NET(oL && ssh.AcceptUserAuthReply({rPkt.data(), *oL}).is_ok() &&
              ssh.State() == SshTransportState::Authenticated &&
              ssh.BuildChannelDataPacket(0U, chB, pkt) &&
              ssh.State() == SshTransportState::ChannelOpen && pL);
    icmp[0] = icmp[2] = icmp[3] = 0U;
    const std::uint16_t cs = BareMetalNetif::ComputeInternetChecksum({icmp.data(), *pL});
    icmp[2] = static_cast<std::uint8_t>(cs >> 8U), icmp[3] = static_cast<std::uint8_t>(cs & 0xFFU);
    const auto pR = NetworkDiagnostics::EvaluatePingReply({icmp.data(), *pL}, 0x1234U, 5042ULL);
    CHECK_NET(pR && pR->matched && pR->rttMs == 42ULL);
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
