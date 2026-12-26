/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   EfuseSecurity.cpp
 *
 * Reads ESP32-S3 eFuse blocks for factory MAC, anti-rollback version, flash
 * encryption parity, Secure Boot V2 state, and HMAC key-purpose flags.
 * Read-only MMIO access; zero heap allocation; single-threaded usage.
 */

#include "gbx/Bootloader/Esp32S3/EfuseSecurity.hpp"

#include "gbx/Bootloader/Esp32S3/Registers.hpp"

namespace gbx::bootloader::esp32s3
{
namespace
{

u32 PopCount32(u32 value) noexcept
{
    u32 count = 0;
    while (value != 0)
    {
        count += (value & 1);
        value >>= 1;
    }
    return count;
}

bool IsHmacKeyPurpose(u32 purpose) noexcept
{
    return purpose == regs::kEfuseKeyPurposeHmacDownAll ||
           purpose == regs::kEfuseKeyPurposeHmacDownJtag ||
           purpose == regs::kEfuseKeyPurposeHmacDownDs || purpose == regs::kEfuseKeyPurposeHmacUp;
}

} // namespace

void EfuseSecurity::Init() noexcept
{
    const u32 mac0 = regs::ReadReg(regs::kEfuseRdMacSpiSys0Reg);
    const u32 mac1 = regs::ReadReg(regs::kEfuseRdMacSpiSys1Reg) & 0xFFFF;

    m_mac[0] = static_cast<u8>((mac1 >> 8) & 0xFF);
    m_mac[1] = static_cast<u8>(mac1 & 0xFF);
    m_mac[2] = static_cast<u8>((mac0 >> 24) & 0xFF);
    m_mac[3] = static_cast<u8>((mac0 >> 16) & 0xFF);
    m_mac[4] = static_cast<u8>((mac0 >> 8) & 0xFF);
    m_mac[5] = static_cast<u8>(mac0 & 0xFF);

    FormatSerial();
}

void EfuseSecurity::FormatSerial() noexcept
{
    m_serial.Set("GBX-");
    for (u8 byte : m_mac)
    {
        m_serial.AppendHex(byte, true, false, 2);
    }
}

HardwareSecuritySnapshot EfuseSecurity::ReadSnapshot() const noexcept
{
    HardwareSecuritySnapshot snap{};
    const u32 data1 = regs::ReadReg(regs::kEfuseRdRepeatData1Reg);
    const u32 data2 = regs::ReadReg(regs::kEfuseRdRepeatData2Reg);
    const u32 data3 = regs::ReadReg(regs::kEfuseRdRepeatData3Reg);

    snap.secure_boot_v2_enabled = (data2 & regs::kEfuseSecureBootEn) != 0;

    const u32 cryptCnt =
        (data1 >> regs::kEfuseSpiBootCryptCntShift) & regs::kEfuseSpiBootCryptCntMask;
    snap.flash_encryption_xts_aes256 = (PopCount32(cryptCnt) & 1) != 0;

    const u32 secVerBits =
        (data3 >> regs::kEfuseSecureVersionShift) & regs::kEfuseSecureVersionMask;
    snap.efuse_anti_rollback_version = PopCount32(secVerBits);

    const u32 purposes[6] = {
        (data1 >> regs::kEfuseKeyPurpose0Shift) & 0x0F,
        (data1 >> regs::kEfuseKeyPurpose1Shift) & 0x0F,
        (data2 >> regs::kEfuseKeyPurpose2Shift) & 0x0F,
        (data2 >> regs::kEfuseKeyPurpose3Shift) & 0x0F,
        (data2 >> regs::kEfuseKeyPurpose4Shift) & 0x0F,
        (data2 >> regs::kEfuseKeyPurpose5Shift) & 0x0F,
    };

    for (u32 purpose : purposes)
    {
        if (IsHmacKeyPurpose(purpose))
        {
            snap.efuse_hmac_slot_present = true;
            break;
        }
    }

    snap.owner_ed25519_key_set = m_ownerKeyPresent;
    return snap;
}

std::string_view EfuseSecurity::DeviceSerial() const noexcept
{
    return m_serial.View();
}

} // namespace gbx::bootloader::esp32s3
