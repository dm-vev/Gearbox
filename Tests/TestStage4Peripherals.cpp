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

#include <array>
#include <cassert>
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

using namespace gbx::hardware;
using namespace gbx::environment::audio_mixer_service;
using namespace gbx::environment::navigation_service;
using gbx::foundation::Status;
using gbx::foundation::StatusCode;

class MemoryBlockDevice final : public abstract::IBlockStorageDevice
{
public:
    static constexpr std::size_t kSectorCount = 16U;
    static constexpr std::size_t kSectorBytes = 512U;

    std::string_view component_name() const noexcept override { return "test.ramdisk"; }
    Status initialize() noexcept override { return Status::ok(); }
    Status set_power_state(abstract::HardwarePowerState) noexcept override { return Status::ok(); }
    abstract::HardwarePowerState power_state() const noexcept override
    {
        return abstract::HardwarePowerState::Active;
    }
    abstract::HardwareHealthReport health_report() const noexcept override { return {}; }
    bool is_media_present() const noexcept override { return m_present; }
    bool is_write_protected() const noexcept override { return m_ro; }
    std::uint32_t media_generation() const noexcept override { return 1U; }
    gbx::foundation::Expected<std::uint32_t> probe_media() noexcept override { return 1U; }
    abstract::BlockStorageGeometry geometry() const noexcept override
    {
        return {kSectorBytes, kSectorCount, true, m_ro, 4U, 8U};
    }
    Status read_card_identification(abstract::BlockCardIdentification&) const noexcept override
    {
        return StatusCode::NotSupported;
    }
    Status read_blocks(std::uint64_t lba, std::size_t cnt,
                       std::span<std::uint8_t> dst) noexcept override
    {
        if (lba + cnt > kSectorCount || dst.size() < cnt * kSectorBytes)
            return StatusCode::OutOfRange;
        std::memcpy(dst.data(), m_data.data() + (lba * kSectorBytes), cnt * kSectorBytes);
        return Status::ok();
    }
    Status write_blocks(std::uint64_t lba, std::size_t cnt,
                        std::span<const std::uint8_t> src) noexcept override
    {
        if (m_ro)
            return StatusCode::ReadOnlyFileSystem;
        if (lba + cnt > kSectorCount || src.size() < cnt * kSectorBytes)
            return StatusCode::OutOfRange;
        std::memcpy(m_data.data() + (lba * kSectorBytes), src.data(), cnt * kSectorBytes);
        return Status::ok();
    }
    Status erase_blocks(std::uint64_t, std::size_t) noexcept override { return Status::ok(); }
    Status flush() noexcept override { return Status::ok(); }
    abstract::BlockStorageStatistics statistics() const noexcept override { return {}; }

    std::array<std::uint8_t, kSectorCount * kSectorBytes> m_data{};
    bool m_present{true};
    bool m_ro{false};
};

class BitWriter
{
public:
    explicit BitWriter(std::span<std::uint8_t> out) noexcept
        : m_out(out)
    {
    }
    void WriteBits(std::uint32_t val, std::uint32_t count) noexcept
    {
        for (std::uint32_t i = 0U; i < count; ++i)
        {
            const std::uint32_t bit = (val >> (count - 1U - i)) & 1U;
            m_out[m_byte] = static_cast<std::uint8_t>((m_out[m_byte] << 1U) | bit);
            if (++m_bit == 8U)
            {
                m_bit = 0U;
                ++m_byte;
            }
        }
    }
    void Align() noexcept
    {
        if (m_bit != 0U)
        {
            m_out[m_byte] <<= (8U - m_bit);
            m_bit = 0U;
            ++m_byte;
        }
    }
    std::span<std::uint8_t> m_out{};
    std::size_t m_byte{0U};
    std::uint8_t m_bit{0U};
};

struct MemSink
{
    std::array<std::uint8_t, 4096U> buf{};
    std::size_t len{0U};
    std::uint32_t syncs{0U};
    static gbx::foundation::Status WriteAt(void* c, std::uint64_t off,
                                           std::span<const std::uint8_t> d) noexcept
    {
        auto* s = static_cast<MemSink*>(c);
        if (off + d.size() > s->buf.size())
            return gbx::foundation::StatusCode::BufferTooSmall;
        std::memcpy(s->buf.data() + off, d.data(), d.size());
        if (off + d.size() > s->len)
            s->len = static_cast<std::size_t>(off + d.size());
        return gbx::foundation::Status::ok();
    }
    static gbx::foundation::Status Append(void* c, std::span<const std::uint8_t> d) noexcept
    {
        return WriteAt(c, static_cast<MemSink*>(c)->len, d);
    }
    static gbx::foundation::Status Sync(void* c) noexcept
    {
        static_cast<MemSink*>(c)->syncs += 1U;
        return gbx::foundation::Status::ok();
    }
};

void MakeCbw(std::uint32_t tag, std::uint32_t len, std::uint8_t flags,
             std::span<const std::uint8_t> cdb, std::span<std::uint8_t, 31U> out) noexcept
{
    std::memset(out.data(), 0, out.size());
    gbx::foundation::write_little_endian_u32(out.data(),
                                             realizations::UsbBotConstants::kCbwSignature);
    gbx::foundation::write_little_endian_u32(out.data() + 4U, tag);
    gbx::foundation::write_little_endian_u32(out.data() + 8U, len);
    out[12] = flags;
    out[14] = static_cast<std::uint8_t>(cdb.size());
    std::memcpy(out.data() + 15U, cdb.data(), cdb.size());
}

void FeedNmea(realizations::Esp32S3GnssUartDriver& drv, std::string_view payload) noexcept
{
    std::uint8_t x = 0U;
    for (char c : payload)
        x ^= static_cast<std::uint8_t>(c);
    char line[128]{};
    const int n = std::snprintf(line, sizeof(line), "$%.*s*%02X\r\n",
                                static_cast<int>(payload.size()), payload.data(), x);
    assert(n > 0);
    drv.EnqueueRxBytes({reinterpret_cast<const std::uint8_t*>(line), static_cast<std::size_t>(n)});
}

void TestI2sAudioDriver() noexcept
{
    realizations::Esp32S3I2sConfig badCfg{};
    badCfg.txDoutGpio = 30U;
    assert(!badCfg.ArePinsValid());

    alignas(16) std::array<std::uint8_t, 4096U> txArena{};
    alignas(16) std::array<std::uint8_t, 4096U> rxArena{};
    realizations::Esp32S3I2sAudioOutput tx{};
    assert(tx.BindTxDmaArena(txArena).is_ok() && tx.initialize().is_ok());
    assert(tx.VerifyTxDescriptorRing() && tx.set_volume_permille(1000U).is_ok());
    assert(tx.set_amplifier_muted(false, true).is_ok());

    std::array<std::int16_t, 256U> pcm{};
    pcm.fill(16000);
    const auto wr = tx.write_samples(pcm);
    assert(wr.has_value() && wr.value() == 256U && tx.RampEnvelopePermille() == 1000U);
    assert(tx.PendingTxBytes() == 512U && tx.ServiceTxDmaSlot() == 2048U);
    assert(tx.output_statistics().dma_underrun_count == 1U);
    tx.reset_underrun_counter();
    assert(tx.output_statistics().dma_underrun_count == 0U);

    realizations::Esp32S3I2sAudioInput rx{};
    assert(rx.BindRxDmaArena(rxArena).is_ok() && rx.initialize().is_ok());
    assert(rx.VerifyRxDescriptorRing() && rx.PushRxDmaSamples(pcm).is_ok());
    assert(rx.input_statistics().peak_amplitude_permille > 480U);
    std::array<std::int16_t, 256U> captured{};
    const auto rd = rx.read_samples(captured);
    assert(rd.has_value() && rd.value() == 256U && captured[0] == 16000);
}

void TestGnssUartDriver() noexcept
{
    realizations::Esp32S3GnssUartConfig cfg{};
    cfg.baudRate = 38400U;
    realizations::Esp32S3GnssUartDriver drv{};
    assert(cfg.IsValid() && drv.SetUartConfig(cfg).is_ok() && drv.initialize().is_ok());

    FeedNmea(drv, "GNGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,");
    FeedNmea(drv, "GNRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230324,003.1,W");
    const auto c1 = drv.pump_serial_stream();
    FeedNmea(drv, "GNGSA,A,3,04,05,09,12,,,,,,,,,2.5,1.3,2.1");
    FeedNmea(drv, "GPGSV,1,1,02,04,45,120,42,09,30,210,38");
    const std::string_view bad = "$GNGGA,123519,0000.000,N,0000.000,E,1,01,9.9,0.0,M,,,,*FF\r\n";
    drv.EnqueueRxBytes({reinterpret_cast<const std::uint8_t*>(bad.data()), bad.size()});

    const auto consumed = drv.pump_serial_stream();
    abstract::GnssRawFix fix{};
    assert(c1.has_value() && consumed.has_value() && (c1.value() + consumed.value()) > 100U &&
           drv.poll_latest_fix(fix).is_ok());
    assert(fix.fix_valid && fix.satellites_used == 8U && fix.fix_dimension == 3U);
    assert(fix.latitude_e7 > 481100000 && fix.latitude_e7 < 481200000 &&
           fix.utc_unix_seconds > 1711152000LL);
    assert(drv.Satellites().size() == 2U && drv.ParserStats().nmeaChecksumErrors == 1U);

    std::array<std::uint8_t, 100U> ubx{0xB5U, 0x62U, 0x01U, 0x07U, 92U};
    std::uint8_t* p = ubx.data() + 6U;
    gbx::foundation::write_little_endian_u16(p + 4U, 2026U);
    const std::uint8_t navFields[][2] = {{6, 12}, {7, 26}, {8, 12}, {20, 3}, {21, 1}, {23, 11}};
    for (const auto& f : navFields)
        p[f[0]] = f[1];
    gbx::foundation::write_little_endian_u32(p + 24U, 376173000U);
    gbx::foundation::write_little_endian_u32(p + 28U, 557558000U);
    gbx::foundation::write_little_endian_u32(p + 36U, 156000U);
    std::uint8_t ckA = 0U, ckB = 0U;
    realizations::GnssProtocolParser::ComputeUbxChecksum({ubx.data() + 2U, 96U}, ckA, ckB);
    ubx[98] = ckA;
    ubx[99] = ckB;
    drv.EnqueueRxBytes(ubx);
    assert(drv.pump_serial_stream().has_value() && drv.poll_latest_fix(fix).is_ok());
    assert(fix.fix_valid && fix.satellites_used == 11U && fix.latitude_e7 == 557558000);
    assert(drv.ParserStats().ubxNavPvtCount == 1U);
    assert(
        drv.set_power_save_profile(abstract::GnssPowerSaveProfile::SoftwareBackupStandby).is_ok());
}

void TestUsbSubsystems() noexcept
{
    MemoryBlockDevice disk{};
    std::array<std::uint8_t, 512U> bounce{}, sector{}, rdOut{};
    realizations::Esp32S3UsbModeController usb{};
    assert(usb.BindMscBounceBuffer(bounce).is_ok() && usb.initialize().is_ok());
    assert(usb.configure_mode(abstract::UsbDeviceMode::MassStorageBlockBridge, nullptr).code() ==
           gbx::foundation::StatusCode::InvalidArgument);

    abstract::UsbMassStorageLunBinding lun{&disk, false, 1U};
    assert(usb.configure_mode(abstract::UsbDeviceMode::MassStorageBlockBridge, &lun).is_ok());
    std::array<std::uint8_t, 31U> cbw{};
    std::array<std::uint8_t, 13U> csw{};
    const std::array<std::uint8_t, 6U> inq = {0x12, 0, 0, 0, 36, 0};
    MakeCbw(1U, 36U, 0x80U, inq, cbw);
    std::array<std::uint8_t, 36U> inqOut{};
    assert(usb.MassStorage().ProcessCbw(cbw).is_ok() &&
           usb.MassStorage().ReadDataIn(inqOut).value() == 36U);
    assert(std::memcmp(inqOut.data() + 8U, "GBXOS", 5U) == 0 &&
           usb.MassStorage().BuildCsw(csw).is_ok() && csw[12] == 0U);

    const std::array<std::uint8_t, 10U> cap = {0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    MakeCbw(2U, 8U, 0x80U, cap, cbw);
    std::array<std::uint8_t, 8U> capOut{};
    assert(usb.MassStorage().ProcessCbw(cbw).is_ok() &&
           usb.MassStorage().ReadDataIn(capOut).value() == 8U);
    assert(gbx::foundation::read_big_endian_u32(capOut.data()) == 15U &&
           usb.MassStorage().BuildCsw(csw).is_ok());

    const std::array<std::uint8_t, 10U> wr10 = {0x2A, 0, 0, 0, 0, 2, 0, 0, 1, 0};
    sector.fill(0xA5U);
    MakeCbw(3U, 512U, 0x00U, wr10, cbw);
    assert(usb.MassStorage().ProcessCbw(cbw).is_ok() &&
           usb.MassStorage().WriteDataOut(sector).value() == 512U);
    assert(usb.MassStorage().BuildCsw(csw).is_ok() && disk.m_data[2U * 512U] == 0xA5U);

    const std::array<std::uint8_t, 10U> rd10 = {0x28, 0, 0, 0, 0, 2, 0, 0, 1, 0};
    MakeCbw(4U, 512U, 0x80U, rd10, cbw);
    assert(usb.MassStorage().ProcessCbw(cbw).is_ok() &&
           usb.MassStorage().ReadDataIn(rdOut).value() == 512U);
    assert(rdOut[511] == 0xA5U && usb.MassStorage().BuildCsw(csw).is_ok() && csw[12] == 0U);

    lun.read_only = true;
    assert(usb.configure_mode(abstract::UsbDeviceMode::MassStorageBlockBridge, &lun).is_ok());
    MakeCbw(5U, 512U, 0x00U, wr10, cbw);
    assert(usb.MassStorage().ProcessCbw(cbw).is_ok() && usb.MassStorage().BuildCsw(csw).is_ok() &&
           csw[12] == 1U);

    assert(usb.configure_mode(abstract::UsbDeviceMode::CdcAcmSerial).is_ok());
    const std::uint8_t lc[7] = {0x00, 0xC2, 0x01, 0x00, 0, 0, 8};
    assert(usb.CdcSerial().SetLineCoding(lc).is_ok() && usb.cdc_host_baud_rate() == 115200U);
    usb.CdcSerial().SetControlLineState(0x01U);
    const std::string_view cmd = "ping\r\n";
    (void)usb.CdcSerial().PushHostRxBytes(
        {reinterpret_cast<const std::uint8_t*>(cmd.data()), cmd.size()});
    assert(usb.is_cdc_terminal_connected() && usb.CdcSerial().PumpShellCommands() == 1U);
    std::array<std::uint8_t, 16U> txOut{};
    assert(usb.CdcSerial().PopHostTxBytes(txOut) == 6U &&
           std::memcmp(txOut.data(), "pong\r\n", 6U) == 0);

    bool latched = false;
    usb.RegisterFastbootLatchCallback(
        [](void* ctx, std::uint32_t) noexcept -> gbx::foundation::Status
        {
            *static_cast<bool*>(ctx) = true;
            return gbx::foundation::Status::ok();
        },
        &latched);
    assert(usb.RequestFastbootHandoff(1U).is_ok() && latched && usb.IsFastbootHandoffPending());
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
    assert(hdr.has_value() && hdr.value().sampleRateHz == 16000U &&
           hdr.value().totalFrames == 512U);
    const auto decCnt = WavReader::DecodePcmFrames(
        hdr.value(), {sink.buf.data() + hdr.value().dataOffsetBytes, hdr.value().dataSizeBytes},
        decoded);
    assert(decCnt.has_value() && decCnt.value() == 512U && decoded[100] == tone[100]);

    std::array<std::uint8_t, 1024U> flacArena{}, mp3Arena{};
    FlacDecoder flac{};
    assert(flac.BindWorkArena(flacArena).is_ok());
    std::array<std::uint8_t, 64U> frame{};
    BitWriter bw{frame};
    const std::uint32_t fields[][2] = {{0x3FFE, 14}, {0, 2}, {6, 4}, {4, 4}, {0, 4},
                                       {4, 3},       {0, 1}, {0, 8}, {15, 8}};
    for (const auto& f : fields)
        bw.WriteBits(f[0], f[1]);
    bw.WriteBits(FlacDecoder::ComputeCrc8({frame.data(), bw.m_byte}), 8);
    bw.WriteBits(0, 8);
    bw.WriteBits(0x1234, 16);
    bw.Align();
    bw.WriteBits(FlacDecoder::ComputeCrc16({frame.data(), bw.m_byte}), 16);
    std::array<std::int16_t, 16U> flacOut{};
    std::size_t consumed = 0U;
    const auto fs = flac.DecodeFrame({frame.data(), bw.m_byte}, flacOut, consumed);
    assert(fs.has_value() && fs.value() == 16U && flacOut[0] == 0x1234 && flacOut[15] == 0x1234);

    Mp3StreamDecoder mp3{};
    assert(mp3.BindWorkArena(mp3Arena).is_ok());
    std::array<std::uint8_t, 440U> mp3Buf{0xAA, 0xBB, 0xFF, 0xFB, 0x90, 0x64};
    std::array<std::int16_t, 2304U> mp3Out{};
    const auto mp3Dec = mp3.DecodeFrame(mp3Buf, mp3Out, consumed);
    assert(mp3Dec.has_value() && mp3Dec.value() == 2304U &&
           mp3.LastFrameInfo().sampleRateHz == 44100U);
}

void TestNavigationTiles() noexcept
{
    NavigationBroker broker{};
    GnssStreamBridge bridge{broker};
    gbx::api::navigation::GnssBridgeFix bfix{557558000, 376173000, 156000, 0U, 0U,  100U,
                                             0LL,       0ULL,      9U,     3U, true};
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
           gpxStats.value().segmentCount == 2U);
    assert(xml.find("Ridge &amp; Lake") != std::string_view::npos &&
           xml.find("</gpx>") != std::string_view::npos);

    std::uint16_t colorSeed = 0x1234U;
    std::array<std::uint8_t, 64U> cacheArena{};
    std::array<std::uint8_t, 128U> scratch{};
    GbtTileReader reader{};
    auto loader = [](void* ctx, std::uint8_t z, std::uint32_t x, std::uint32_t,
                     std::span<std::uint8_t> dst) noexcept -> gbx::foundation::Expected<std::size_t>
    {
        const std::uint16_t seed = *static_cast<std::uint16_t*>(ctx);
        gbx::api::navigation::GbtTileHeader h{
            1U, gbx::api::navigation::GbtTileEncoding::RawRgb565, z, 0U, 4U, 4U, x, 0U, 32U, 0U};
        GbtTileReader::EncodeHeader(h, std::span<std::uint8_t, 24U>{dst.data(), 24U});
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            gbx::foundation::write_little_endian_u16(dst.data() + 24U + (i * 2U),
                                                     static_cast<std::uint16_t>(seed + x));
        }
        gbx::foundation::write_little_endian_u32(
            dst.data() + 56U, gbx::foundation::Crc32::Compute(dst.subspan(24U, 32U)));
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
