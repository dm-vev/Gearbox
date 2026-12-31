/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiBlobOsiV9Stubs.cpp
 *
 * Timer, NVS, TRNG, logging, and coexistence slot handlers backing the
 * ESP32-S3 120-slot `wifi_osi_funcs_t` v9 table (zero FreeRTOS).
 */

#include "Esp32S3WifiBlobOsiV9Internal.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"

#if defined(GEARBOX_TARGET_ESP32S3)
extern "C"
{
    void GbxWifiDiagLog(const char* msg) noexcept;
    void GbxWifiDiagLogRc(const char* tag, int rc) noexcept;
    int net80211_printf(const char*, ...) { return 0; }
    int pp_printf(const char*, ...) { return 0; }
    int phy_printf(const char*, ...) { return 0; }
    void coex_pti_print() {}
    int puts(const char*) { return 0; }
}
#endif

namespace gbx::hardware::realizations::blob_osi_detail
{
namespace
{
std::uint32_t g_sleepLockDepth = 0U;

[[nodiscard]] std::uint32_t ReadTimerSlotHandle(void* timer) noexcept
{
    if (timer == nullptr)
    {
        return Esp32S3WifiOsiAdapter::kInvalidHandle;
    }
    const std::uintptr_t rawPtr = reinterpret_cast<std::uintptr_t>(timer);
    if (rawPtr <= (Esp32S3WifiOsiAdapter::kMaxTimers + 1U))
    {
        return DecodeHandle(timer);
    }
    return DecodeHandle(*static_cast<void**>(timer));
}

#if defined(__XTENSA__)
constexpr std::uint32_t kEfuseRdMacSpiSys0Reg = 0x60007044U;
constexpr std::uint32_t kEfuseRdMacSpiSys1Reg = 0x60007048U;
constexpr std::uint32_t kWdevRndReg = 0x600350B0U;

[[nodiscard]] inline std::uint32_t MmioRead(std::uint32_t addr) noexcept
{
    return *reinterpret_cast<volatile std::uint32_t*>(static_cast<std::uintptr_t>(addr));
}
#endif
} // namespace

std::int32_t BlobEventPost(const char*, std::int32_t eventId, void* eventData,
                           std::size_t eventDataSize, std::uint32_t)
{
    static_cast<void>(eventId);
    static_cast<void>(eventData);
    static_cast<void>(eventDataSize);
    return 0;
}
std::uint32_t BlobGetFreeHeapSize()
{
    return static_cast<std::uint32_t>(Esp32S3WifiOsiPool::kPsramTargetBytes);
}
void BlobSleepLockAcquire()
{
    ++g_sleepLockDepth;
}
void BlobSleepLockRelease()
{
    if (g_sleepLockDepth > 0U)
    {
        --g_sleepLockDepth;
    }
}
int BlobUpdateCountry(const char*)
{
    return 0;
}
int BlobReadMac(std::uint8_t* mac, unsigned int type)
{
    if (mac == nullptr)
    {
        return -1;
    }
    const std::uint8_t fallback[6] = {0x02U, 0x47U, 0x42U, 0x58U, 0x06U, 0x01U};
#if defined(__XTENSA__)
    const std::uint32_t lo = MmioRead(kEfuseRdMacSpiSys0Reg);
    const std::uint32_t hi = MmioRead(kEfuseRdMacSpiSys1Reg) & 0xFFFFU;
    const bool valid = !((lo == 0U && hi == 0U) || (lo == 0xFFFFFFFFU && hi == 0xFFFFU));
    if (valid)
    {
        mac[0] = static_cast<std::uint8_t>((hi >> 8U) & 0xFFU);
        mac[1] = static_cast<std::uint8_t>(hi & 0xFFU);
        mac[2] = static_cast<std::uint8_t>((lo >> 24U) & 0xFFU);
        mac[3] = static_cast<std::uint8_t>((lo >> 16U) & 0xFFU);
        mac[4] = static_cast<std::uint8_t>((lo >> 8U) & 0xFFU);
        const std::uint8_t offset = (type <= 3U) ? static_cast<std::uint8_t>(type) : 0U;
        mac[5] = static_cast<std::uint8_t>((lo & 0xFFU) + offset);
        return 0;
    }
#endif
    for (int i = 0; i < 6; ++i)
    {
        mac[i] = fallback[i];
    }
    if (type <= 3U)
    {
        mac[5] = static_cast<std::uint8_t>(mac[5] + static_cast<std::uint8_t>(type));
    }
    return 0;
}
void BlobTimerArm(void* timer, std::uint32_t tmoutMs, bool repeat)
{
    if (auto* osi = GetBoundWifiBlobOsi(); osi != nullptr)
    {
        static_cast<void>(osi->Base().ArmTimer(
            ReadTimerSlotHandle(timer), static_cast<std::uint64_t>(tmoutMs) * 1000ULL, repeat));
    }
}
void BlobTimerArmUs(void* timer, std::uint32_t us, bool repeat)
{
    if (auto* osi = GetBoundWifiBlobOsi(); osi != nullptr)
    {
        static_cast<void>(osi->Base().ArmTimer(ReadTimerSlotHandle(timer), us, repeat));
    }
}
void BlobTimerDisarm(void* timer)
{
    if (auto* osi = GetBoundWifiBlobOsi(); osi != nullptr)
    {
        static_cast<void>(osi->Base().DisarmTimer(ReadTimerSlotHandle(timer)));
    }
}
void BlobTimerDone(void* timer)
{
    if (auto* osi = GetBoundWifiBlobOsi(); osi != nullptr)
    {
        static_cast<void>(osi->Base().DestroyTimer(ReadTimerSlotHandle(timer)));
    }
    if (timer != nullptr &&
        reinterpret_cast<std::uintptr_t>(timer) > (Esp32S3WifiOsiAdapter::kMaxTimers + 1U))
    {
        *static_cast<void**>(timer) = nullptr;
    }
}
void BlobTimerSetfn(void* timer, void* pfunction, void* parg)
{
    auto* osi = GetBoundWifiBlobOsi();
    if (osi == nullptr || timer == nullptr)
    {
        return;
    }
    const auto cb = reinterpret_cast<OsiTimerCallback>(pfunction);
    const std::uint32_t existing = ReadTimerSlotHandle(timer);
    if (existing < Esp32S3WifiOsiAdapter::kMaxTimers &&
        osi->Base().RebindTimer(existing, cb, parg).is_ok())
        return;
    const auto res = osi->Base().CreateTimer(cb, parg);
    if (res.has_value())
        *static_cast<void**>(timer) = EncodeHandle(*res);
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    else
        GbxWifiDiagLogRc("[WiFi] tmr_oom=", -1);
#endif
}
std::int64_t BlobEspTimerGetTime()
{
    auto* osi = GetBoundWifiBlobOsi();
    return (osi != nullptr) ? static_cast<std::int64_t>(osi->Base().MonotonicTimeUs()) : 0;
}
int BlobNvsSetI8(std::uint32_t, const char*, std::int8_t) { return 0; }
int BlobNvsGetI8(std::uint32_t, const char*, std::int8_t*) { return -1; }
int BlobNvsSetU8(std::uint32_t, const char*, std::uint8_t) { return 0; }
int BlobNvsGetU8(std::uint32_t, const char*, std::uint8_t*) { return -1; }
int BlobNvsSetU16(std::uint32_t, const char*, std::uint16_t) { return 0; }
int BlobNvsGetU16(std::uint32_t, const char*, std::uint16_t*) { return -1; }
int BlobNvsOpen(const char*, unsigned int, std::uint32_t* h) { if (h) *h = 1U; return 0; }
void BlobNvsClose(std::uint32_t) {}
int BlobNvsCommit(std::uint32_t) { return 0; }
int BlobNvsSetBlob(std::uint32_t, const char*, const void*, std::size_t) { return 0; }
int BlobNvsGetBlob(std::uint32_t, const char*, void*, std::size_t*) { return -1; }
int BlobNvsEraseKey(std::uint32_t, const char*) { return 0; }
int BlobGetRandom(std::uint8_t* buf, std::size_t len)
{
    if (buf == nullptr)
    {
        return -1;
    }
#if defined(__XTENSA__)
    std::size_t off = 0U;
    while (off < len)
    {
        const std::uint32_t word = MmioRead(kWdevRndReg);
        for (std::uint32_t b = 0U; b < 4U && off < len; ++b)
        {
            buf[off++] = static_cast<std::uint8_t>((word >> (b * 8U)) & 0xFFU);
        }
    }
#else
    for (std::size_t i = 0U; i < len; ++i)
    {
        buf[i] = static_cast<std::uint8_t>(BlobRand() & 0xFFU);
    }
#endif
    return 0;
}
int BlobGetTime(void* t)
{
    if (t != nullptr)
    {
        const std::int64_t us = BlobEspTimerGetTime();
        auto* words = static_cast<std::int64_t*>(t);
        words[0] = us / 1000000LL;
        words[1] = us % 1000000LL;
    }
    return 0;
}
unsigned long BlobRandomUlong()
{
    return static_cast<unsigned long>(BlobRand());
}
std::uint32_t BlobSlowclkCalGet()
{
    return 2048U;
}
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
void AppendChar(char* out, std::size_t cap, std::size_t& pos, char ch) noexcept
{
    if ((pos + 1U) < cap)
        out[pos++] = ch;
}
void AppendUint(char* out, std::size_t cap, std::size_t& pos, unsigned long v, unsigned base,
                int minDigits) noexcept
{
    char tmp[16]{};
    int n = 0;
    do
    {
        const unsigned d = static_cast<unsigned>(v % base);
        tmp[n++] = static_cast<char>((d < 10U) ? ('0' + d) : ('a' + (d - 10U)));
        v /= base;
    } while (v != 0UL && n < 16);
    while (n < minDigits && n < 16)
        tmp[n++] = '0';
    while (n > 0)
        AppendChar(out, cap, pos, tmp[--n]);
}
std::size_t MiniVsnprintf(char* out, std::size_t cap, const char* fmt, va_list ap) noexcept
{
    std::size_t pos = 0U;
    for (const char* p = fmt; *p != '\0' && (pos + 1U) < cap; ++p)
    {
        if (*p != '%') { AppendChar(out, cap, pos, *p); continue; }
        ++p;
        int pad = 0;
        if (*p == '0') { ++p; if (*p >= '0' && *p <= '9') { pad = *p - '0'; ++p; } }
        if (*p == 's') { const char* s = va_arg(ap, const char*); for (s = s ? s : "(null)"; *s; ++s) AppendChar(out, cap, pos, *s); }
        else if (*p == 'd') { int v = va_arg(ap, int); if (v < 0) { AppendChar(out, cap, pos, '-'); AppendUint(out, cap, pos, static_cast<unsigned long>(-static_cast<long>(v)), 10U, pad); } else AppendUint(out, cap, pos, static_cast<unsigned long>(v), 10U, pad); }
        else if (*p == 'u') AppendUint(out, cap, pos, va_arg(ap, unsigned int), 10U, pad);
        else if (*p == 'x' || *p == 'X') AppendUint(out, cap, pos, va_arg(ap, unsigned int), 16U, pad);
        else if (*p == 'p') { AppendChar(out, cap, pos, '0'); AppendChar(out, cap, pos, 'x'); AppendUint(out, cap, pos, reinterpret_cast<std::uintptr_t>(va_arg(ap, void*)), 16U, 0); }
        else if (*p == 'c') AppendChar(out, cap, pos, static_cast<char>(va_arg(ap, int)));
        else if (*p == '\0') break;
        else AppendChar(out, cap, pos, *p);
    }
    out[pos] = '\0';
    return pos;
}
#endif
void BlobLogWrite(unsigned int, const char*, const char*, ...) {}
void BlobLogWritev(unsigned int level, const char*, const char* fmt, va_list args)
{
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    if (level <= 2U && fmt != nullptr)
    {
        char line[160]{};
        if (MiniVsnprintf(line, sizeof(line), fmt, args) > 0U)
            GbxWifiDiagLog(line);
    }
#else
    static_cast<void>(level);
    static_cast<void>(fmt);
    static_cast<void>(args);
#endif
}
std::uint32_t BlobLogTimestamp()
{
    return static_cast<std::uint32_t>(BlobEspTimerGetTime() / 1000LL);
}
void BlobCoexConditionSet(std::uint32_t, bool) {}
int BlobCoexWifiRequest(std::uint32_t, std::uint32_t, std::uint32_t) { return 0; }
int BlobCoexWifiRelease(std::uint32_t) { return 0; }
int BlobCoexWifiChannelSet(std::uint8_t, std::uint8_t) { return 0; }
int BlobCoexEventDurationGet(std::uint32_t, std::uint32_t* d) { if (d) *d = 0U; return 0; }
int BlobCoexPtiGet(std::uint32_t, std::uint8_t* p) { if (p) *p = 0U; return 0; }
void BlobCoexSchmStatusBitOp(std::uint32_t, std::uint32_t) {}
int BlobCoexSchmIntervalSet(std::uint32_t) { return 0; }
std::uint32_t BlobCoexSchmIntervalGet() { return 0U; }
std::uint8_t BlobCoexSchmCurrPeriodGet() { return 0U; }
void* BlobCoexSchmCurrPhaseGet() { return nullptr; }
int BlobCoexSchmRegisterCb(int, int (*)(int)) { return 0; }
int BlobCoexRegisterStartCb(int (*)()) { return 0; }
int BlobCoexSchmFlexSet(std::uint8_t) { return 0; }
std::uint8_t BlobCoexSchmFlexGet() { return 0U; }
void* BlobCoexSchmGetPhaseByIdx(int) { return nullptr; }

} // namespace gbx::hardware::realizations::blob_osi_detail
