/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Test Suite (Host ASan + UBSan)
 * Module: TestStage4Peripherals
 * File:   TestStage4Peripherals.cpp
 *
 * Host tests for Stage 4A Peripherals: I2S0/1 GDMA audio, UART1 GNSS NMEA/UBX,
 * USB MSC BOT+SCSI / CDC Serial / Mode Controller, WAV/FLAC/MP3 codecs, tone
 * synthesizer, WAV recorder, GPX track logger, and `.gbt` tile cache.
 */

#include "TestAssert.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Environment/AudioMixerService/FlacDecoder.hpp"
#include "gbx/Environment/AudioMixerService/Mp3StreamDecoder.hpp"
#include "gbx/Environment/AudioMixerService/ToneSynthesizer.hpp"
#include "gbx/Environment/AudioMixerService/VoiceRecorderEngine.hpp"
#include "gbx/Environment/AudioMixerService/WavCodec.hpp"
#include "gbx/Environment/NavigationService/GbtTileReader.hpp"
#include "gbx/Environment/NavigationService/GnssStreamBridge.hpp"
#include "gbx/Environment/NavigationService/GpxTrackLogger.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Hardware/Realizations/Esp32S3GnssUartDriver.hpp"
#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"
#include "gbx/Hardware/Realizations/Esp32S3UsbModeController.hpp"

namespace
{
using U8 = std::uint8_t;
using U16 = std::uint16_t;
using U32 = std::uint32_t;
using Bytes = std::span<const U8>;
using namespace gbx::hardware;
using namespace gbx::hardware::realizations;
using namespace gbx::environment::audio_mixer_service;
using namespace gbx::environment::navigation_service;
using namespace gbx::foundation;
class MemoryBlockDevice final : public abstract::IBlockStorageDevice
{
public:
    static constexpr std::size_t kSectorCount = 16U, kSectorBytes = 512U;
    std::string_view component_name() const noexcept override { return "test.ramdisk"; }
    Status initialize() noexcept override { return Status::ok(); }
    Status set_power_state(abstract::HardwarePowerState) noexcept override { return Status::ok(); }
    abstract::HardwarePowerState power_state() const noexcept override
    {
        return abstract::HardwarePowerState::Active;
    }
    abstract::HardwareHealthReport health_report() const noexcept override { return {}; }
    bool is_media_present() const noexcept override { return true; }
    bool is_write_protected() const noexcept override { return false; }
    U32 media_generation() const noexcept override { return 1U; }
    Expected<U32> probe_media() noexcept override { return 1U; }
    abstract::BlockStorageGeometry geometry() const noexcept override
    {
        return {kSectorBytes, kSectorCount, true, false, 4U, 8U};
    }
    Status read_card_identification(abstract::BlockCardIdentification&) const noexcept override
    {
        return StatusCode::NotSupported;
    }
    Status rw(bool wr, std::uint64_t lba, std::size_t cnt, U8* p, std::size_t sz) noexcept
    {
        if (lba + cnt > kSectorCount || sz < cnt * kSectorBytes)
        {
            return StatusCode::OutOfRange;
        }
        U8* d = m_data.data() + (lba * kSectorBytes);
        std::memcpy(wr ? d : p, wr ? p : d, cnt * kSectorBytes);
        return Status::ok();
    }
    Status read_blocks(std::uint64_t lba, std::size_t cnt, std::span<U8> dst) noexcept override
    {
        return rw(false, lba, cnt, dst.data(), dst.size());
    }
    Status write_blocks(std::uint64_t lba, std::size_t cnt, Bytes src) noexcept override
    {
        return rw(true, lba, cnt, const_cast<U8*>(src.data()), src.size());
    }
    Status erase_blocks(std::uint64_t, std::size_t) noexcept override { return Status::ok(); }
    Status flush() noexcept override { return Status::ok(); }
    abstract::BlockStorageStatistics statistics() const noexcept override { return {}; }
    std::array<U8, kSectorCount * kSectorBytes> m_data{};
};
struct BitWriter
{
    std::span<U8> m_out{};
    std::size_t m_byte{0U};
    U8 m_bit{0U};
    void WriteBits(U32 val, U32 count) noexcept
    {
        for (U32 i = 0U; i < count; ++i)
        {
            U8 b = static_cast<U8>((m_out[m_byte] << 1U) | ((val >> (count - 1U - i)) & 1U));
            m_out[m_byte] = b;
            m_byte += (++m_bit == 8U) ? (m_bit = 0U, 1U) : 0U;
        }
    }
    void Align() noexcept
    {
        if (m_bit != 0U)
        {
            WriteBits(0U, 8U - m_bit);
        }
    }
};
struct MemSink
{
    std::array<U8, 4096U> buf{};
    std::size_t len{0U};
    std::uint32_t syncs{0U};
    static Status WriteAt(void* c, std::uint64_t off, Bytes d) noexcept
    {
        auto* s = static_cast<MemSink*>(c);
        if (off + d.size() > s->buf.size())
        {
            return StatusCode::BufferTooSmall;
        }
        std::memcpy(s->buf.data() + off, d.data(), d.size());
        s->len = (off + d.size() > s->len) ? static_cast<std::size_t>(off + d.size()) : s->len;
        return Status::ok();
    }
    static Status Append(void* c, Bytes d) noexcept
    {
        return WriteAt(c, static_cast<MemSink*>(c)->len, d);
    }
    static Status Sync(void* c) noexcept
    {
        static_cast<MemSink*>(c)->syncs += 1U;
        return Status::ok();
    }
};
void MakeCbw(U32 tag, U32 len, U8 flags, Bytes cdb, std::span<U8, 31U> out) noexcept
{
    std::memset(out.data(), 0, out.size());
    write_little_endian_u32(out.data(), UsbBotConstants::kCbwSignature);
    write_little_endian_u32(out.data() + 4U, tag);
    write_little_endian_u32(out.data() + 8U, len);
    out[12] = flags;
    out[14] = static_cast<U8>(cdb.size());
    std::memcpy(out.data() + 15U, cdb.data(), cdb.size());
}

void FeedNmea(Esp32S3GnssUartDriver& drv, std::string_view payload) noexcept
{
    U8 x = 0U;
    for (char c : payload)
    {
        x ^= static_cast<U8>(c);
    }
    char line[128]{};
    const int n = std::snprintf(line, sizeof(line), "$%.*s*%02X\r\n",
                                static_cast<int>(payload.size()), payload.data(), x);
    assert(n > 0);
    drv.EnqueueRxBytes({reinterpret_cast<const U8*>(line), static_cast<std::size_t>(n)});
}

void TestI2sAudioDriver() noexcept
{
    Esp32S3I2sConfig badCfg{};
    badCfg.txDoutGpio = 30U;
    assert(!badCfg.ArePinsValid());
    alignas(16) std::array<U8, 4096U> txArena{}, rxArena{};
    Esp32S3I2sAudioOutput tx{};
    assert(tx.BindTxDmaArena(txArena).is_ok() && tx.initialize().is_ok());
    assert(tx.VerifyTxDescriptorRing() && tx.set_volume_permille(1000U).is_ok());
    assert(tx.set_amplifier_muted(false, true).is_ok());
    std::array<std::int16_t, 256U> pcm{};
    pcm.fill(16000);
    std::memset(txArena.data() + 512U, 0xFF, 1536U);
    assert(tx.write_samples(pcm).value() == 256U && tx.RampEnvelopePermille() == 1000U);
    assert(tx.PendingTxBytes() == 512U && tx.ServiceTxDmaSlot() == 2048U);
    assert(tx.output_statistics().dma_underrun_count == 1U && !txArena[512U] && !txArena[2047U]);
    tx.reset_underrun_counter();
    assert(tx.output_statistics().dma_underrun_count == 0U);
    Esp32S3I2sAudioInput rx{};
    assert(rx.BindRxDmaArena(rxArena).is_ok() && rx.initialize().is_ok());
    assert(rx.VerifyRxDescriptorRing() && rx.PushRxDmaSamples(pcm).is_ok());
    assert(rx.input_statistics().peak_amplitude_permille > 480U);
    std::array<std::int16_t, 256U> captured{};
    assert(rx.read_samples(captured).value() == 256U && captured[0] == 16000);
}

void TestGnssUartDriver() noexcept
{
    Esp32S3GnssUartConfig cfg{};
    cfg.baudRate = 38400U;
    Esp32S3GnssUartDriver drv{};
    assert(cfg.IsValid() && drv.SetUartConfig(cfg).is_ok() && drv.initialize().is_ok());
    FeedNmea(drv, "GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,");
    FeedNmea(drv, "GNRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230324,003.1,W");
    const auto c1 = drv.pump_serial_stream();
    FeedNmea(drv, "GNGSA,A,3,04,05,09,12,,,,,,,,,2.5,1.3,2.1");
    FeedNmea(drv, "GPGSV,1,1,02,04,45,120,42,09,30,210,38");
    const std::string_view bad = "$GNGGA,123519,0000.000,N,0000.000,E,1,01,9.9,0.0,M,,,,*FF\r\n";
    drv.EnqueueRxBytes({reinterpret_cast<const U8*>(bad.data()), bad.size()});
    const auto consumed = drv.pump_serial_stream();
    abstract::GnssRawFix fix{};
    assert(c1.has_value() && consumed.has_value() && (c1.value() + consumed.value()) > 100U &&
           drv.poll_latest_fix(fix).is_ok());
    assert(fix.fix_valid && fix.satellites_used == 8U && fix.fix_dimension == 3U);
    assert(fix.latitude_e7 > 481100000 && fix.latitude_e7 < 481200000 &&
           fix.utc_unix_seconds > 1711152000LL);
    assert(drv.Satellites().size() == 2U && drv.ParserStats().nmeaChecksumErrors == 1U);
    std::array<U8, 100U> ubx{0xB5U, 0x62U, 0x01U, 0x07U, 92U};
    U8* p = ubx.data() + 6U;
    write_little_endian_u16(p + 4U, 2026U);
    const U8 navFields[][2] = {{6, 12}, {7, 26}, {8, 12}, {20, 3}, {21, 1}, {23, 11}};
    for (const auto& f : navFields)
    {
        p[f[0]] = f[1];
    }
    write_little_endian_u32(p + 24U, 376173000U);
    write_little_endian_u32(p + 28U, 557558000U);
    write_little_endian_u32(p + 36U, 156000U);
    std::uint8_t ckA = 0U, ckB = 0U;
    GnssProtocolParser::ComputeUbxChecksum({ubx.data() + 2U, 96U}, ckA, ckB);
    ubx[98] = ckA;
    ubx[99] = ckB;
    drv.EnqueueRxBytes(ubx);
    assert(drv.pump_serial_stream().has_value() && drv.poll_latest_fix(fix).is_ok());
    assert(fix.fix_valid && fix.satellites_used == 11U && fix.latitude_e7 == 557558000);
    assert(drv.ParserStats().ubxNavPvtCount == 1U);
    auto ps = abstract::GnssPowerSaveProfile::SoftwareBackupStandby;
    assert(drv.set_power_save_profile(ps).is_ok());
}
void TestUsbSubsystems() noexcept
{
    MemoryBlockDevice disk{};
    std::array<std::uint8_t, 512U> bounce{}, sector{}, rdOut{};
    Esp32S3UsbModeController usb{};
    assert(usb.BindMscBounceBuffer(bounce).is_ok() && usb.initialize().is_ok());
    auto badMode = usb.configure_mode(abstract::UsbDeviceMode::MassStorageBlockBridge, nullptr);
    assert(badMode.code() == StatusCode::InvalidArgument);
    abstract::UsbMassStorageLunBinding lun{&disk, false, 1U};
    assert(usb.configure_mode(abstract::UsbDeviceMode::MassStorageBlockBridge, &lun).is_ok());
    std::array<U8, 31U> cbw{};
    std::array<U8, 13U> csw{};
    auto runIn = [&](std::uint32_t tag, std::span<const U8> cdb, std::span<U8> out) noexcept
    {
        MakeCbw(tag, static_cast<std::uint32_t>(out.size()), 0x80U, cdb, cbw);
        assert(usb.MassStorage().ProcessCbw(cbw).is_ok() &&
               usb.MassStorage().ReadDataIn(out).value() == out.size() &&
               usb.MassStorage().BuildCsw(csw).is_ok() && csw[12] == 0U);
    };
    const std::array<U8, 6U> inq = {0x12, 0, 0, 0, 36, 0};
    std::array<U8, 36U> inqOut{};
    runIn(1U, inq, inqOut);
    assert(std::memcmp(inqOut.data() + 8U, "GBXOS", 5U) == 0);
    const std::array<U8, 10U> cap = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    std::array<U8, 8U> capOut{};
    runIn(2U, cap, capOut);
    assert(read_big_endian_u32(capOut.data()) == 15U);
    const std::array<U8, 10U> wr10 = {0x2A, 0, 0, 0, 0, 2, 0, 0, 1, 0};
    sector.fill(0xA5U);
    MakeCbw(3U, 512U, 0x00U, wr10, cbw);
    assert(usb.MassStorage().ProcessCbw(cbw).is_ok() &&
           usb.MassStorage().WriteDataOut(sector).value() == 512U &&
           usb.MassStorage().BuildCsw(csw).is_ok() && disk.m_data[2U * 512U] == 0xA5U);
    const std::array<U8, 10U> rd10 = {0x28, 0, 0, 0, 0, 2, 0, 0, 1, 0};
    runIn(4U, rd10, rdOut);
    assert(rdOut[511] == 0xA5U);
    lun.read_only = true;
    assert(usb.configure_mode(abstract::UsbDeviceMode::MassStorageBlockBridge, &lun).is_ok());
    MakeCbw(5U, 512U, 0x00U, wr10, cbw);
    assert(usb.MassStorage().ProcessCbw(cbw).is_ok() && usb.MassStorage().BuildCsw(csw).is_ok() &&
           csw[12] == 1U);
    assert(usb.configure_mode(abstract::UsbDeviceMode::CdcAcmSerial).is_ok());
    const U8 lc[7] = {0x00, 0xC2, 0x01, 0x00, 0, 0, 8};
    assert(usb.CdcSerial().SetLineCoding(lc).is_ok() && usb.cdc_host_baud_rate() == 115200U);
    usb.CdcSerial().SetControlLineState(0x01U);
    const std::string_view cmd = "ping\r\n";
    (void)usb.CdcSerial().PushHostRxBytes({reinterpret_cast<const U8*>(cmd.data()), cmd.size()});
    assert(usb.is_cdc_terminal_connected() && usb.CdcSerial().PumpShellCommands() == 1U);
    std::array<U8, 16U> txOut{};
    assert(usb.CdcSerial().PopHostTxBytes(txOut) == 6U &&
           std::memcmp(txOut.data(), "pong\r\n", 6U) == 0);
    bool latched = false;
    usb.RegisterFastbootLatchCallback(
        [](void* ctx, std::uint32_t) noexcept -> Status
        {
            *static_cast<bool*>(ctx) = true;
            return Status::ok();
        },
        &latched);
    assert(usb.RequestFastbootHandoff(1U).is_ok() && latched && usb.IsFastbootHandoffPending());
}
void TestMp3RealDecode() noexcept
{
    // ISO/IEC 11172-3 `l3-compl.bit` frames 0..1 (MPEG-1 L3, 48 kHz, 64 kbps, mono, 384 B).
    static constexpr const char kL3Hex[] =
        "fffb54c400000a3060de0cbc6901460ae3f5dc24e1041662a86e0a46783bc07560e801539a4218c000eea64317"
        "2a24a9c6862e1eb3b04b0a28b080430b080e13c1430b4b3ac286708c99a07336033949a7e6cce934fa0d99d26b"
        "9b76935cdbb326b41b75264d7004bf7db5d6ea00077ec1e65a88861d01a0a0a838054ba08094680e2622902fda"
        "342cf628d0d8a2ff6d20485c207c707cc1b3060d986d86d86e0c36c3706e0188d1aa24c1d868f333cf6668f3df"
        "9f99fffa3aecc68d30fac1cefffb54c4040009d81b060fe982812902e081fc2448305800df302c407c3c924dda"
        "833c440c498ab720224ed32b1035f69e556164b282215ce05bb165493d0eb9f8b8b0b9d28539d758f04e2f7d46"
        "1efdc6af69c02b9bd4f454e2af44fa310fc8c1f9004c1c0868400d41e91632a16ae0410261c6c30ad661ec4e92"
        "e104ace6d4396e382af70a38baaaa54b34384c86b216a18818a4bbb5a23a40f6a850f2c568144adb7086110002"
        "25287c06e278e9860da02d660578134602c009e601780546";
    std::array<U8, 400U> buf{'I', 'D', '3', 3, 0, 0, 0, 0, 0, 6};
    auto nib = [](char ch) noexcept { return static_cast<U8>(ch <= '9' ? ch - '0' : ch - 87); };
    for (std::size_t i = 0U; i < 384U; ++i)
    {
        buf[16U + i] = static_cast<U8>((nib(kL3Hex[i * 2U]) << 4U) | nib(kL3Hex[i * 2U + 1U]));
    }
    const std::span<const U8> s{buf};
    std::array<U8, 512U> tiny{};
    std::array<U8, Mp3StreamDecoder::kMinWorkArenaBytes> arena{};
    std::array<std::int16_t, 2304U> pcm{};
    Mp3StreamDecoder mp3{};
    std::size_t c = 0U;
    assert(mp3.DecodeFrame(s, pcm, c).error().code() == StatusCode::InvalidState);
    assert(mp3.BindWorkArena(tiny).code() == StatusCode::InvalidArgument);
    assert(mp3.BindWorkArena(arena).is_ok() && Mp3StreamDecoder::SkipId3v2Tag(s) == 16U);
    assert(mp3.DecodeFrame(s, {pcm.data(), 64U}, c).error().code() == StatusCode::BufferTooSmall);
    assert(c == 0U && mp3.DecodeFrame(s, pcm, c).value() == 1152U && c == 208U);
    assert(mp3.LastFrameInfo().sampleRateHz == 48000U && mp3.LastSideInfo().granuleCount == 2U);
    assert(!mp3.Stats().syncLosses && mp3.DecodeFrame(s.subspan(c), pcm, c).value() == 1152U);
    std::uint64_t sq = 0U;
    for (std::size_t i = 0U; i < 1152U; ++i)
    {
        sq += static_cast<std::uint64_t>(static_cast<std::int64_t>(pcm[i]) * pcm[i]);
    }
    assert(c == 192U && mp3.Stats().framesDecoded == 2U && sq > 1152000000ULL);
    assert(mp3.Stats().samplesProduced == 2304U);
    mp3.Reset();
    assert(!mp3.Stats().framesDecoded && !mp3.LastFrameInfo().sampleRateHz);
    assert(mp3.DecodeFrame(s, pcm, c).value() == 1152U);
    assert(mp3.DecodeFrame(s.subspan(c), pcm, c).value() == 1152U);
}
void TestAudioCodecs() noexcept
{
    MemSink sink{};
    AudioWriteSink ws{&sink, &MemSink::WriteAt, &MemSink::Sync};
    ToneSynthesizer synth{16000U};
    synth.StartMelody(gbx::api::media::AlertMelodyId::MessageChime);
    std::array<std::int16_t, 512U> tone{}, decoded{};
    assert(synth.RenderSamples(tone) == 512U);
    VoiceRecorderEngine rec{};
    assert(rec.StartRecording("/sd/media/recordings/memo.wav", ws, 16000U, 1U, 512U).is_ok());
    assert(rec.IngestSamples(tone).is_ok());
    const auto fin = rec.FinalizeRecording();
    assert(fin.has_value() && fin.value().checkpointsIssued == 1U && sink.syncs >= 2U);
    const auto hdr = WavReader::ParseHeader({sink.buf.data(), sink.len});
    assert(hdr.has_value() && hdr->sampleRateHz == 16000U && hdr->totalFrames == 512U);
    Bytes wavData{sink.buf.data() + hdr->dataOffsetBytes, hdr->dataSizeBytes};
    assert(WavReader::DecodePcmFrames(hdr.value(), wavData, decoded).value() == 512U);
    assert(decoded[100] == tone[100]);
    std::array<std::uint8_t, 1024U> flacArena{};
    FlacDecoder flac{};
    assert(flac.BindWorkArena(flacArena).is_ok());
    std::array<U8, 64U> frame{};
    BitWriter bw{frame};
    constexpr std::uint32_t flds[][2] = {{0x3FFE, 14}, {0, 2}, {6, 4}, {4, 4}, {0, 4},
                                         {4, 3},       {0, 1}, {0, 8}, {15, 8}};
    for (const auto& f : flds)
    {
        bw.WriteBits(f[0], f[1]);
    }
    bw.WriteBits(FlacDecoder::ComputeCrc8({frame.data(), bw.m_byte}), 8);
    bw.WriteBits(0, 8);
    bw.WriteBits(0x1234, 16);
    bw.Align();
    bw.WriteBits(FlacDecoder::ComputeCrc16({frame.data(), bw.m_byte}), 16);
    std::array<std::int16_t, 16U> flacOut{};
    std::size_t consumed = 0U;
    const auto fs = flac.DecodeFrame({frame.data(), bw.m_byte}, flacOut, consumed);
    assert(fs.has_value() && fs.value() == 16U && flacOut[0] == 0x1234 && flacOut[15] == 0x1234);
    TestMp3RealDecode();
}
void TestNavigationTiles() noexcept
{
    using namespace gbx::api::navigation;
    NavigationBroker broker{};
    GnssStreamBridge bridge{broker};
    GnssBridgeFix bfix{557558000, 376173000, 156000, 0U, 0U, 100U, 0LL, 0ULL, 9U, 3U, true};
    assert(bridge.IngestFix(bfix, 1000ULL).is_ok() &&
           broker.EvaluateFreshness(2000ULL) == FixFreshness::Fresh);
    MemSink gpxSink{};
    GpxOutputSink sink{&gpxSink, &MemSink::Append, &MemSink::Sync};
    GpxTrackLogger logger{};
    assert(logger.StartTrack("/sd/maps/tracks/hike.gpx", "Ridge & Lake", sink, 1U).is_ok());
    assert(logger.AppendPoint({557558000, 376173000, 156000, true}, 1766750400LL, 110U).is_ok());
    assert(logger.PauseSegment().is_ok() && logger.ResumeNewSegment().is_ok());
    assert(logger.AppendPoint({557568000, 376183000, 180000, true}, 1766750460LL, 100U).is_ok());
    const auto gpxStats = logger.Finalize();
    const std::string_view xml{reinterpret_cast<const char*>(gpxSink.buf.data()), gpxSink.len};
    assert(gpxStats.has_value() && gpxStats.value().pointCount == 2U &&
           gpxStats.value().segmentCount == 2U &&
           xml.find("Ridge &amp; Lake") != std::string_view::npos &&
           xml.find("</gpx>") != std::string_view::npos);
    std::uint16_t colorSeed = 0x1234U;
    std::array<U8, 64U> cacheArena{};
    std::array<U8, 128U> scratch{};
    GbtTileReader reader{};
    auto loader = [](void* ctx, U8 z, std::uint32_t x, std::uint32_t,
                     std::span<U8> dst) noexcept -> Expected<std::size_t>
    {
        const std::uint16_t seed = *static_cast<std::uint16_t*>(ctx);
        GbtTileHeader h{1U, GbtTileEncoding::RawRgb565, z, 0U, 4U, 4U, x, 0U, 32U, 0U};
        GbtTileReader::EncodeHeader(h, std::span<U8, 24U>{dst.data(), 24U});
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            write_little_endian_u16(dst.data() + 24U + (i * 2U),
                                    static_cast<std::uint16_t>(seed + x));
        }
        write_little_endian_u32(dst.data() + 56U, Crc32::Compute(dst.subspan(24U, 32U)));
        return 60U;
    };
    assert(reader.Initialize(cacheArena, scratch, 4U, 2U, {&colorSeed, loader}).is_ok());
    gbx::api::user_interface::tree::MapOverlayData ov{};
    ov.readTileRow = &GbtTileReader::ReadTileRowCallback;
    ov.tileCtx = &reader;
    std::array<std::uint16_t, 4U> row{};
    assert(ov.readTileRow(ov.tileCtx, 14U, 0, 0, row.data(), 4) && row[0] == 0x1234U);
    assert(ov.readTileRow(ov.tileCtx, 14U, 0, 1, row.data(), 4) && reader.Stats().cacheHits == 1U);
    assert(ov.readTileRow(ov.tileCtx, 14U, 4, 0, row.data(), 4) && row[0] == 0x1235U);
    assert(ov.readTileRow(ov.tileCtx, 14U, 8, 0, row.data(), 4) && reader.Stats().evictions == 1U);
}

} // namespace

int main()
{
    TestI2sAudioDriver();
    TestGnssUartDriver();
    TestUsbSubsystems();
    TestAudioCodecs();
    TestNavigationTiles();
    std::puts("TestStage4Peripherals: PASS");
    return 0;
}
