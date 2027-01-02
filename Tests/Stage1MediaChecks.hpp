// Layer: Verification — companion checks for TestStage1StorageClock.cpp.
#pragma once

void TestSpi2BusArbiter() noexcept
{
    const auto clk80 = Esp32S3Spi2MmioPort::ComputeClockRegister(80000000U);
    const auto clk40 = Esp32S3Spi2MmioPort::ComputeClockRegister(40000000U);
    const auto clk25 = Esp32S3Spi2MmioPort::ComputeClockRegister(25000000U);
    const auto clk8 = Esp32S3Spi2MmioPort::ComputeClockRegister(8000000U);
    const auto clk400k = Esp32S3Spi2MmioPort::ComputeClockRegister(400000U);
    CHECK(clk80.actualClockHz == 80000000U && clk40.actualClockHz == 40000000U);
    CHECK(clk25.actualClockHz <= 25000000U && clk25.actualClockHz >= 20000000U);
    CHECK(clk8.actualClockHz == 8000000U && clk400k.actualClockHz <= 400000U);

    static std::array<std::uint8_t, 512U * 4U> tinyImg{};
    VirtualSdhcSpiPort port{tinyImg};
    Esp32S3Spi2BusArbiter arbiter{port, 2U};
    CHECK(arbiter.InitializeBus().is_ok());
    const auto slotsRes = arbiter.RegisterDefaultDevices();
    CHECK(slotsRes.has_value());
    const Spi2DefaultDeviceSlots slots = slotsRes.value();

    const auto sdLease = arbiter.AcquireBus(slots.storageSlot, 1000U);
    CHECK(sdLease.has_value() && port.m_lastClockHz == Esp32S3Spi2Pins::kSdTransferHz);
    CHECK(arbiter.EnqueueRequest(slots.displaySlot).has_value());
    CHECK(arbiter.EnqueueRequest(slots.radioSlot).has_value());
    CHECK(arbiter.ShouldYield());
    CHECK(arbiter.AcquireBus(slots.displaySlot, 2000U).error().code() == StatusCode::TimedOut);

    const std::uint32_t dummyBefore = port.m_unselectedDummyBytes;
    CHECK(arbiter.ReleaseBus(sdLease.value().ticketId).is_ok());
    CHECK(port.m_unselectedDummyBytes > dummyBefore);

    const auto next1 = arbiter.GrantNextLease();
    CHECK(next1.has_value() && next1.value().clientSlot == slots.radioSlot);
    CHECK(port.m_lastClockHz == Esp32S3Spi2Pins::kRadioDefaultHz);
    CHECK(arbiter.ReleaseBus(next1.value().ticketId).is_ok());

    CHECK(arbiter.SetClientMode(slots.displaySlot, 3U).is_ok());
    const auto next2 = arbiter.GrantNextLease();
    CHECK(next2.has_value() && next2.value().clientSlot == slots.displaySlot);
    CHECK(port.m_lastClockHz == Esp32S3Spi2Pins::kDisplayDefaultHz && port.m_lastSpiMode == 3U);
    CHECK(arbiter.ReleaseBus(next2.value().ticketId).is_ok() && !port.m_csOverlapDetected);

    // Multi-ticket contention: waiting AcquireBus MUST preserve pending ticket IDs intact!
    const auto pendingRadio = arbiter.EnqueueRequest(slots.radioSlot);
    CHECK(pendingRadio.has_value());
    CHECK(arbiter.AcquireBus(slots.storageSlot, 500U).error().code() == StatusCode::TimedOut);
    const auto radioGrant = arbiter.GrantNextLease();
    CHECK(radioGrant.has_value() && radioGrant.value().ticketId == pendingRadio.value());
    CHECK(arbiter.ReleaseBus(radioGrant.value().ticketId).is_ok());
}

void CheckSdBursts(Esp32S3SdSpiDevice& sdDev, VirtualSdhcSpiPort& spiPort) noexcept
{
    std::array<std::uint8_t, 512U * 6U> rawSix{};
    std::array<std::uint8_t, 512U * 6U> rawSixRd{};
    rawSix.fill(0x5AU);
    rawSix[4U * 512U] = 0xA5U;
    CHECK(sdDev.write_blocks(900U, 6U, rawSix).is_ok());
    const auto stops = spiPort.m_stopCount;
    CHECK(sdDev.read_blocks(900U, 6U, rawSixRd).is_ok() && rawSixRd == rawSix);
    CHECK(spiPort.m_stopCount == stops + 2U); // Four sectors, then two.
    spiPort.m_stopR1 = 0x04U;
    CHECK(sdDev.read_blocks(900U, 2U, rawSixRd) == StatusCode::ProtocolError);
    spiPort.m_stopR1 = 0U;
    CHECK(sdDev.flush().is_ok());
}

void TestSdSpiFat32LfnEject() noexcept
{
    static std::array<std::uint8_t, 512U * 1024U> sdImage{}; // 512 KiB virtual SDHC card
    sdImage.fill(0U);
    VirtualSdhcSpiPort spiPort{sdImage, 0xCAFE0001U};
    Esp32S3Spi2BusArbiter arbiter{spiPort};
    CHECK(arbiter.InitializeBus().is_ok());
    const auto slots = arbiter.RegisterDefaultDevices();
    CHECK(slots.has_value());

    Esp32S3SdSpiDevice sdDev{arbiter, slots.value().storageSlot, SdSpiDriverConfig{},
                             ReadCardDetectFromPort, &spiPort};
    CHECK(sdDev.initialize().is_ok());
    CHECK(sdDev.is_media_present() && sdDev.media_generation() == 1U);
    CHECK(sdDev.ActiveClockHz() == Esp32S3Spi2Pins::kSdTransferHz);
    CHECK(sdDev.geometry().total_blocks == 1024ULL);
    CHECK(spiPort.m_unselectedDummyBytes >= 10U);

    // Format and mount real FAT32 filesystem over SPI SD driver.
    CHECK(Fat32FileSystem::FormatVolume(sdDev, "GBXSD", 1U).is_ok());
    Fat32FileSystem fat{};
    CHECK(fat.Mount(sdDev).is_ok());
    const auto fsBefore = fat.StatFs();
    CHECK(fsBefore.has_value() && fsBefore.value().freeBytes > 0ULL);

    // Multi-cluster UTF-8 LFN (Cyrillic) write/read + directory traversal + rename.
    CHECK(fat.Mkdir("/docs").is_ok());
    const std::string_view cyrillicPath =
        "/docs/\xD0\x97\xD0\xB0\xD0\xBC\xD0\xB5\xD1\x82\xD0\xBA\xD0\xB0_2026.txt";
    const auto h = fat.Open(cyrillicPath, GBX_OPEN_READ_WRITE | GBX_OPEN_CREATE);
    CHECK(h.has_value());
    std::array<std::uint8_t, 1400U> payload{};
    for (std::size_t i = 0U; i < payload.size(); ++i)
    {
        payload[i] = static_cast<std::uint8_t>((i * 37U + 11U) & 0xFFU);
    }
    const auto wr = fat.Write(h.value(), 0ULL, payload);
    CHECK(wr.has_value() && wr.value() == payload.size());
    CHECK(fat.Sync(h.value()).is_ok());
    CHECK(fat.Close(h.value()).is_ok());

    const auto fsAfter = fat.StatFs();
    CHECK(fsAfter.has_value() && fsAfter.value().freeBytes < fsBefore.value().freeBytes);

    // Verify ReadDir decodes the exact UTF-8 Cyrillic LFN name.
    GbxDirectoryEntry dirEnt{};
    const auto hasEnt = fat.ReadDir("/docs", 0ULL, dirEnt);
    CHECK(hasEnt.has_value() && hasEnt.value());
    const std::string_view dirName{dirEnt.name, dirEnt.name_length};
    CHECK(dirName == "\xD0\x97\xD0\xB0\xD0\xBC\xD0\xB5\xD1\x82\xD0\xBA\xD0\xB0_2026.txt");

    // Verify multi-cluster read-back matches byte-for-byte.
    const auto hRd = fat.Open(cyrillicPath, GBX_OPEN_READ);
    CHECK(hRd.has_value());
    std::array<std::uint8_t, 1400U> readBack{};
    const auto rd = fat.Read(hRd.value(), 0ULL, readBack);
    CHECK(rd.has_value() && rd.value() == payload.size() && readBack == payload);
    CHECK(fat.Close(hRd.value()).is_ok());

    CheckSdBursts(sdDev, spiPort);

    // Hot-eject must fence all subsequent FAT32 operations immediately.
    spiPort.m_cardInserted = false;
    sdDev.NotifyHotEject();
    CHECK(!sdDev.is_media_present() && sdDev.media_generation() == 2U);
    CHECK(fat.Stat(cyrillicPath).error().code() == StatusCode::MediaRemoved);
    CHECK(fat.StatFs().error().code() == StatusCode::MediaRemoved);
    CHECK(!spiPort.m_csOverlapDetected);
}

void TestLittleFsPowerLossWearLeveling() noexcept
{
    static std::array<std::uint8_t, 4096U * 24U> norImg{}; // 24 x 4 KiB blocks
    MemoryNorFlashPort norPort{norImg};
    norPort.ResetErased();
    Esp32S3FlashBlockDevice flashDev{&norPort};
    CHECK(flashDev.initialize().is_ok());

    LittleFsVolume lfs{};
    CHECK(lfs.Format(flashDev).is_ok());
    const auto tel0 = lfs.Telemetry();
    CHECK(tel0.activeSuperblockSlot == 0U && tel0.committedRevision == 1ULL);

    // Write initial committed v1 file.
    const auto h1 = lfs.Open("/config.bin", GBX_OPEN_READ_WRITE | GBX_OPEN_CREATE);
    CHECK(h1.has_value());
    const std::array<std::uint8_t, 8U> v1{'V', '1', '_', 'S', 'A', 'F', 'E', '!'};
    CHECK(lfs.Write(h1.value(), 0ULL, v1).has_value() && lfs.Close(h1.value()).is_ok());

    for (std::uint8_t iter = 0U; iter < 22U; ++iter)
    {
        const auto hw = lfs.Open("/wear.dat", GBX_OPEN_READ_WRITE | GBX_OPEN_CREATE);
        CHECK(hw.has_value());
        std::array<std::uint8_t, 64U> blk{};
        blk.fill(iter);
        CHECK(lfs.Write(hw.value(), 0ULL, blk).has_value() && lfs.Close(hw.value()).is_ok());
    }
    const auto wearTel = lfs.Telemetry();
    const std::uint32_t wearSpread =
        static_cast<std::uint32_t>(wearTel.maxDataEraseCount) - wearTel.minDataEraseCount;
    CHECK(wearTel.maxDataEraseCount >= 1U && wearSpread <= 2U);

    // Power-loss test 1: cut power mid-data-block programming (128 bytes into write).
    const auto hCut1 = lfs.Open("/config.bin", GBX_OPEN_READ_WRITE);
    CHECK(hCut1.has_value());
    const std::array<std::uint8_t, 512U> v2Corrupt{};
    norPort.ArmPowerCutAfterBytes(128U);
    CHECK(!lfs.Write(hCut1.value(), 0ULL, v2Corrupt).has_value() && norPort.WasPowerCutTriggered());
    norPort.ClearPowerCut();
    lfs.Unmount();

    LittleFsVolume lfsRec1{};
    CHECK(lfsRec1.Mount(flashDev).is_ok());
    const auto hVer1 = lfsRec1.Open("/config.bin", GBX_OPEN_READ);
    CHECK(hVer1.has_value());
    std::array<std::uint8_t, 8U> rx1{};
    const auto rd1 = lfsRec1.Read(hVer1.value(), 0ULL, rx1);
    CHECK(rd1.has_value() && rd1.value() == v1.size() && rx1 == v1 &&
          lfsRec1.Close(hVer1.value()).is_ok());

    // Power-loss test 2: allow data block erase+program (2 ops), cut during superblock write!
    const auto hCut2 = lfsRec1.Open("/config.bin", GBX_OPEN_READ_WRITE);
    CHECK(hCut2.has_value());
    const std::array<std::uint8_t, 8U> v3{'V', '3', '_', 'H', 'A', 'L', 'F', '!'};
    norPort.ArmPowerCutAfterOps(2U);
    CHECK(!lfsRec1.Write(hCut2.value(), 0ULL, v3).has_value() && norPort.WasPowerCutTriggered());
    norPort.ClearPowerCut();
    lfsRec1.Unmount();

    LittleFsVolume lfsRec2{};
    CHECK(lfsRec2.Mount(flashDev).is_ok());
    const auto hVer2 = lfsRec2.Open("/config.bin", GBX_OPEN_READ);
    CHECK(hVer2.has_value());
    std::array<std::uint8_t, 8U> rx2{};
    const auto rd2 = lfsRec2.Read(hVer2.value(), 0ULL, rx2);
    CHECK(rd2.has_value() && rd2.value() == v1.size() && rx2 == v1 &&
          lfsRec2.Close(hVer2.value()).is_ok());
    CHECK(lfsRec2.Mkdir("/keepdir").is_ok() &&
          lfsRec2.Rename("/config.bin", "/keepdir").code() == StatusCode::IsDirectory);

    MockFlashCorePark corePark{};
    flashDev.SetCoreParkHooks(corePark.Hooks());
    std::array<std::uint8_t, 4096U> secBuf{};
    CHECK(flashDev.read_blocks(0U, 1U, secBuf).is_ok() && corePark.parkCalls == 1U &&
          corePark.resumeCalls == 1U);
    corePark.rejectPark = true;
    CHECK(flashDev.erase_blocks(0U, 1U).code() == StatusCode::TimedOut &&
          corePark.resumeCalls == 1U);
    flashDev.SetCoreParkHooks({});
}
