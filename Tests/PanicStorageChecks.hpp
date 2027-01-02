/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   PanicStorageChecks.hpp
 *
 * Persistence failure injection using the dual-core host fixture.
 */
#pragma once

struct PanicStore
{
    std::array<std::uint8_t, kPanicSlotBytes> rtcSlot{};
    std::array<std::uint8_t, kPanicSlotBytes> sectorSlot{};
    std::uint32_t lastSectorOffset{0U};
    std::uint32_t filesWritten{0U};
    StaticString<64> lastPath{};
    std::uint32_t metaUpdated{0U};
    std::uint32_t metaFaultPc{0U};
    bool failSd{false};
    bool failFile{false};
    bool failRaw{false};
    bool failRead{false};
};

void TestPanicRetry(PanicStore& store, MinidumpWriter& writer, const GbxCrashMinidump& dump)
{
    store.failRaw = true;
    CHECK(writer.RecordWorld0Panic(dump, 1, 2, 0).error().code() == StatusCode::InputOutputError);
    CHECK(store.rtcSlot[0] != 0);
    store.failRaw = false;
    CHECK(writer.RecordWorld0Panic(dump, 1, 2, 0).has_value());
    const auto pending = store.rtcSlot;
    store.failFile = true;
    CHECK(writer.HarvestPendingKernelPanic().error().code() == StatusCode::NoSpaceLeft);
    CHECK(store.rtcSlot == pending && store.sectorSlot == pending);
    store.failFile = false;
    store.failRead = true;
    CHECK(writer.HarvestPendingKernelPanic().error().code() == StatusCode::InputOutputError);
    store.failRead = false;
    store.failRaw = true;
    CHECK(writer.HarvestPendingKernelPanic().error().code() == StatusCode::InputOutputError);
    CHECK(store.rtcSlot == pending && store.sectorSlot == pending);
    store.failRaw = false;
    store.failSd = true;
    const auto retry = writer.HarvestPendingKernelPanic();
    CHECK(retry.has_value() && !retry.value().mirroredToSd);
    CHECK(!writer.HarvestPendingKernelPanic().has_value());
    CHECK(writer.RecordWorld0Panic(dump, 1, 2, 0).has_value());
    store.sectorSlot = pending;
    CHECK(writer.HarvestPendingKernelPanic().has_value() && store.sectorSlot == pending);
    CHECK(writer.HarvestPendingKernelPanic().has_value() && !store.sectorSlot[0]);
}

void TestMinidumpWriterTwoTier() noexcept
{
    PanicStore store{};
    MinidumpStorageHooks hooks{};
    hooks.rtcSlowPanicSlot = store.rtcSlot;
    hooks.context = &store;
    hooks.writeFile = [](std::string_view path, std::span<const std::uint8_t>, void* ctx) noexcept
    {
        auto* s = static_cast<PanicStore*>(ctx);
        if (s->failFile && path.starts_with("/flash/"))
            return Status{StatusCode::NoSpaceLeft};
        if (s->failSd && path.starts_with("/sd/"))
        {
            return Status{StatusCode::InternalError};
        }
        ++s->filesWritten;
        (void)s->lastPath.assign(path);
        return Status::ok();
    };
    hooks.writeRawSector =
        [](std::uint32_t offset, std::span<const std::uint8_t> data, void* ctx) noexcept
    {
        auto* s = static_cast<PanicStore*>(ctx);
        if (s->failRaw)
            return Status{StatusCode::InputOutputError};
        s->lastSectorOffset = offset;
        std::memcpy(s->sectorSlot.data(), data.data(), data.size());
        return Status::ok();
    };
    hooks.readRawSector =
        [](std::uint32_t offset, std::span<std::uint8_t> outData, void* ctx) noexcept
    {
        auto* s = static_cast<PanicStore*>(ctx);
        if (s->failRead)
            return Status{StatusCode::InputOutputError};
        if (offset != kPanicReservedFlashOffset || outData.size() > s->sectorSlot.size())
        {
            return Status{StatusCode::NotFound};
        }
        std::memcpy(outData.data(), s->sectorSlot.data(), outData.size());
        return Status::ok();
    };
    hooks.updateBootMeta = [](const CrashBootMetaFields& fields, void* ctx) noexcept
    {
        auto* s = static_cast<PanicStore*>(ctx);
        ++s->metaUpdated;
        s->metaFaultPc = fields.lastFaultPc;
        return Status::ok();
    };

    MinidumpWriter writer(hooks);
    GbxCrashMinidump dump{};
    dump.struct_size = sizeof(GbxCrashMinidump);
    dump.magic = GBX_CRASH_MINIDUMP_MAGIC;
    dump.process_id = 42U;
    dump.thread_id = 7U;
    dump.reason = GBX_FAULT_MEMORY_PROTECTION_VIOLATION;
    dump.core_id = 1U;
    dump.instruction_pointer = 0x42401234ULL;
    dump.stack_pointer = 0x3FC94000ULL;
    dump.architecture_tag = GBX_SOC_TAG_ESPRESSIF_ESP32S3;
    std::memcpy(dump.process_name, "app_demo", 9U);

    // Tier 1: World1 fault writes /flash/crash/w1_0.dmp + /sd/sys/crash/w1_0.dmp.
    const auto w1 = writer.WriteWorld1FaultDump(dump);
    CHECK(w1.has_value() && w1.value().ringSlot == 0U && w1.value().mirroredToSd &&
          store.filesWritten == 2U);

    // Tier 2: World0 panic persists 512 B packet into RTC_SLOW_MEM + 0x01F000 + boot meta.
    const auto w0 = writer.RecordWorld0Panic(dump, 29U, 3U, 0U);
    CHECK(w0.has_value() && store.lastSectorOffset == kPanicReservedFlashOffset &&
          store.metaUpdated == 1U && store.metaFaultPc == 0x42401234U);
    // Simulate brownout wiping RTC_SLOW_MEM; harvest must fall back to Flash 0x01F000 & clear it.
    store.rtcSlot.fill(0U);
    const auto harvested = writer.HarvestPendingKernelPanic();
    CHECK(harvested.has_value() && harvested.value().mirroredToSd);
    CHECK(writer.HarvestPendingKernelPanic().error().code() == StatusCode::ChecksumMismatch);
    TestPanicRetry(store, writer, dump);
}
