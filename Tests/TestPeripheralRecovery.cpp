// Layer: Verification — bounded hardware recovery and transport admission.
#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"
#include "gbx/Environment/MeshRadioService/MeshDaemon.hpp"
#include "gbx/Hardware/Controllers/Audio/Es7210Capture.hpp"
#include "gbx/Hardware/Realizations/Esp32S3GnssUartDriver.hpp"
#include "gbx/Hardware/Realizations/Esp32S3I2sAudioDriver.hpp"
#include <array>
#include <cassert>
#include <cstdint>
#include <string_view>

namespace
{
using namespace gbx::hardware::realizations;
using gbx::foundation::StatusCode;
using Byte = std::uint8_t;
namespace mr = gbx::api::mesh_radio;
namespace mesh = gbx::environment::mesh_radio_service;

void TxWrap() noexcept
{
    alignas(16) std::array<Byte, 4096> arena{};
    Esp32S3I2sAudioOutput tx;
    assert(tx.BindTxDmaArena(arena).is_ok() && tx.initialize().is_ok());
    assert(!tx.configure_stream({16000, 1, 24}).is_ok());
    assert(tx.set_volume_permille(1000).is_ok());
    for (const auto rate : {8000U, 16000U, 22050U, 44100U, 48000U})
    {
        assert(tx.configure_stream({rate, 2, 16}).is_ok());
        assert(tx.set_amplifier_muted(false, false).is_ok());
        for (unsigned round = 0; round < 7; ++round)
        {
            std::array<std::int16_t, 6> pcm{};
            pcm.fill(static_cast<std::int16_t>(round + 1));
            assert(tx.write_samples(pcm).value() == pcm.size());
            assert(tx.ServiceTxDmaSlot() == 2048);
            const auto base = (round % 2) * 2048;
            assert(arena[base] == round + 1 && arena[base + 10] == round + 1 && !arena[base + 12]);
            assert(!tx.PendingTxBytes() && tx.VerifyTxDescriptorRing());
        }
        std::array<std::int16_t, 1030> full{};
        full.fill(1000);
        assert(tx.write_samples(full).value() == 1024);
        assert(!tx.write_samples(full).value());
        assert(tx.ServiceTxDmaSlot());
        const auto underruns = tx.output_statistics().dma_underrun_count;
        assert(tx.set_amplifier_muted(true, true).is_ok());
        assert(tx.ServiceTxDmaSlot(true));
        assert(tx.RampEnvelopePermille() == 0 &&
               tx.output_statistics().dma_underrun_count == underruns);
        assert(arena[0] == (950 % 256) && arena[2] == arena[0] && !arena[80]);
        assert(tx.set_amplifier_muted(false, true).is_ok());
        assert(tx.write_samples(full).value() == 1024 && tx.RampEnvelopePermille() == 1000);
    }
    assert(tx.Shutdown().is_ok() && !tx.write_samples({}).has_value());
}

void RxWrap() noexcept
{
    alignas(16) std::array<Byte, 4096> arena{};
    Esp32S3I2sAudioInput rx;
    assert(rx.BindRxDmaArena(arena).is_ok() && rx.initialize().is_ok());
    std::array<std::int16_t, 1> out{};
    for (unsigned n = 0; n < 10; ++n)
    {
        const auto slot = n % 2;
        auto& desc = const_cast<I2sDmaDescriptor&>(rx.RxDescriptors()[slot]);
        arena[2048 * slot] = n + 1;
        arena[2048 * slot + 2] = n + 2;
        desc.ConfigureTransfer(2048, n < 3 ? (n == 0 ? 0 : n == 1 ? 3 : 2050) : 4, true, false);
        if (n < 3)
            assert(rx.read_samples(out).error().code() == StatusCode::HardwareFault);
        else
        {
            assert(rx.read_samples(out).value() == 1 && out[0] == static_cast<int>(n) + 1 &&
                   !desc.IsDmaOwned());
            assert(rx.read_samples(out).value() == 1 && out[0] == static_cast<int>(n) + 2);
        }
        assert(desc.IsDmaOwned() && desc.LengthBytes() == 0 && rx.VerifyRxDescriptorRing());
    }
    assert(rx.input_statistics().dma_overrun_count == 3);
    std::array<std::int16_t, 2049> large{};
    assert(!rx.PushRxDmaSamples(large).is_ok() && rx.read_samples(out).value() == 0);
}

void Codec() noexcept
{
    using Adc = gbx::hardware::controllers::Es7210Capture;
    struct Bus
    {
        std::array<Byte, 256> regs{};
        int nack{-1};
    } bus;
    Adc adc{&bus,
            [](void* ctx, Byte reg, Byte& v) noexcept
            {
                v = static_cast<Bus*>(ctx)->regs[reg];
                return true;
            },
            [](void* ctx, Byte reg, Byte v) noexcept
            {
                auto& port = *static_cast<Bus*>(ctx);
                if (port.nack == reg)
                    return false;
                port.regs[reg] = v;
                return true;
            }};
    assert(!adc.Start().is_ok());
    bus.regs[Adc::Reg::kChipIdHigh] = 0x72;
    bus.regs[Adc::Reg::kChipIdLow] = 0x10;
    bus.nack = 0x11;
    assert(adc.Start().code() == StatusCode::InputOutputError);
    bus.nack = -1;
    assert(adc.Start().is_ok() && bus.regs[0x11] == 0x60 && bus.regs[0x43] == 0x18);
    assert(adc.Stop().is_ok() && bus.regs[0x4b] == 0xff);
}

void Feed(Esp32S3GnssUartDriver& gps, std::string_view data) noexcept
{
    gps.EnqueueRxBytes({reinterpret_cast<const Byte*>(data.data()), data.size()});
    assert(gps.pump_serial_stream().has_value());
}

void Sentence(Esp32S3GnssUartDriver& gps, std::string_view body) noexcept
{
    Byte check{};
    for (auto ch : body)
        check ^= static_cast<Byte>(ch);
    constexpr auto digits = "0123456789ABCDEF";
    const char end[]{'*', digits[check >> 4], digits[check & 15], '\r', '\n'};
    Feed(gps, "$");
    Feed(gps, body);
    assert(!gps.PositionUpdated());
    Feed(gps, {end, sizeof(end)});
}

void Gnss() noexcept
{
    Esp32S3GnssUartDriver gps;
    assert(gps.initialize().is_ok());
    std::array<Byte, 260> noise{};
    gps.EnqueueRxBytes(std::span{noise}.first(249));
    assert(gps.pump_serial_stream().value() == 249);
    constexpr auto rmc = "GNRMC,123519,A,4807.038,N,01131.000,E,0,0,230324,,";
    Sentence(gps, rmc);
    gbx::hardware::abstract::GnssRawFix fix{};
    assert(gps.PositionUpdated() && gps.TimeUpdated() && gps.poll_latest_fix(fix).is_ok());
    assert(fix.fix_valid && fix.fix_dimension == 2);
    Feed(gps, "$GNGGA,invalid*11\r\n");
    assert(!gps.PositionUpdated() && !gps.TimeUpdated());
    assert(!GnssProtocolParser::VerifyNmeaChecksum("$A*41junk"));
    Sentence(gps, "GNGGA,114000,4860.123,N,01131.000,E,1,08,0.9,4,M,,");
    assert(!gps.PositionUpdated());
    Feed(gps, "$GNRMC,123");
    gps.EnqueueRxBytes(noise);
    assert(gps.ParserStats().ringOverflows == 4 && gps.pump_serial_stream().value() == 256);
    assert(gps.poll_latest_fix(fix).is_ok() && !fix.fix_valid);
    std::array<Byte, 100> pvt{0xb5, 0x62, 1, 7, 92};
    pvt[26] = 3;
    pvt[27] = 1;
    gps.EnqueueRxBytes(pvt);
    assert(gps.pump_serial_stream().value() == 100 && gps.ParserStats().ubxChecksumErrors == 1);
    GnssProtocolParser::ComputeUbxChecksum({pvt.data() + 2, 96}, pvt[98], pvt[99]);
    Feed(gps, "$broken\xB5");
    for (auto byte : pvt)
    {
        gps.EnqueueRxBytes({&byte, 1});
        assert(gps.pump_serial_stream().value() == 1);
    }
    assert(gps.PositionUpdated() && !gps.TimeUpdated() && gps.poll_latest_fix(fix).is_ok() &&
           fix.fix_valid);
    pvt[26] = 5;
    GnssProtocolParser::ComputeUbxChecksum({pvt.data() + 2, 96}, pvt[98], pvt[99]);
    gps.EnqueueRxBytes(pvt);
    assert(gps.pump_serial_stream().value() == 100 && gps.poll_latest_fix(fix).is_ok() &&
           !fix.fix_valid);
    using Profile = gbx::hardware::abstract::GnssPowerSaveProfile;
    std::array<Byte, 16> pm{};
    assert(gps.BuildUbxBackupCommand(0, pm) == 16 && pm[14] == 0x4d && pm[15] == 0x3b);
    assert(gps.set_power_save_profile(Profile::SoftwareBackupStandby).is_ok());
    gps.EnqueueRxBytes(pvt);
    assert(!gps.pump_serial_stream().value());
    assert(gps.set_power_save_profile(Profile::ContinuousFullPerformance).is_ok());
    assert(!gps.pump_serial_stream().value());
    Sentence(gps, rmc);
    assert(gps.PositionUpdated());
}

void AckAdmission() noexcept
{
    mesh::MeshDaemon daemon;
    mesh::MeshDaemonConfig cfg;
    cfg.capabilityMask = mesh::MeshDaemon::kCapMeshRadioRaw;
    cfg.capabilityName = mesh::MeshDaemon::kRequiredCapability;
    mesh::VirtualLoraPipe pipe;
    assert(daemon.Init(cfg).is_ok() && daemon.AttachPipe(pipe).is_ok());
    for (unsigned n = 0; n < mr::AckTracker::kCapacity; ++n)
    {
        assert(daemon.QueueDirectText(56, "ack", true, 3, 1).has_value());
        assert(daemon.Pump(1).is_ok());
    }
    assert(!daemon.QueueDirectText(56, "reject", true, 3, 1).has_value());
    assert(daemon.Telemetry(1).queuedTxCount == 0);
}

void PhysicalAdmission() noexcept
{
    mesh::MeshDaemon daemon;
    mesh::MeshDaemonConfig cfg;
    cfg.capabilityMask = mesh::MeshDaemon::kCapMeshRadioRaw;
    cfg.capabilityName = mesh::MeshDaemon::kRequiredCapability;
    cfg.initialPreset = mr::ModemPresetKind::MeshCoreEuNarrow;
    assert(daemon.Init(cfg).is_ok());
    std::array<char, 160> msg{};
    msg.fill('x');
    const auto enqueue = [&]
    { return daemon.QueueDirectText(42, {msg.data(), msg.size()}, false, 3, 1); };
    assert(enqueue().has_value());
    struct Capture
    {
        unsigned air{}, calls{};
        StatusCode result{StatusCode::WouldBlock};
    } record;
    const mesh::MeshTxSink sink{
        &record,
        [](void* context, std::span<const Byte> data, std::uint32_t air,
           std::uint64_t) noexcept -> gbx::foundation::Status
        {
            auto& rec = *static_cast<Capture*>(context);
            assert(air == mr::calculate_packet_airtime_milliseconds(
                              mr::modulation_for_preset(mr::ModemPresetKind::MeshCoreEuNarrow),
                              data.size()));
            ++rec.calls;
            rec.air = air;
            return rec.result;
        }};
    for (auto failure : {StatusCode::WouldBlock, StatusCode::TimedOut})
    {
        record.result = failure;
        assert(daemon.Pump(1, sink).code() == failure);
        const auto stats = daemon.Telemetry(1);
        assert(stats.queuedTxCount == 1 && !stats.rollingTxAirtimeMs && !stats.txFramesSent);
    }
    record.result = StatusCode::Ok;
    assert(daemon.Pump(1, sink).is_ok() && record.air > 1024);
    assert(daemon.Telemetry(1).rollingTxAirtimeMs == record.air);
    for (unsigned n = 0; n < 3000 && daemon.Telemetry(1).remainingTxBudgetMs >= record.air; ++n)
        assert(enqueue().has_value() && daemon.Pump(1, sink).is_ok());
    const auto calls = record.calls;
    assert(enqueue().has_value() && !daemon.Pump(1, sink).is_ok() && record.calls == calls);
}
} // namespace

int main()
{
    TxWrap();
    RxWrap();
    Codec();
    Gnss();
    AckAdmission();
    PhysicalAdmission();
}
