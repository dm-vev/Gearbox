// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
#include "Esp32S3WifiBlobOsiV9Internal.hpp"
#if defined(GEARBOX_TARGET_ESP32S3)
extern "C" void GbxWifiDiagLog(const char* msg) noexcept;
#endif

namespace gbx::hardware::realizations::blob_osi_detail
{
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
namespace
{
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
        if (*p != '%')
        {
            AppendChar(out, cap, pos, *p);
            continue;
        }
        ++p;
        int pad = 0;
        if (*p == '0')
        {
            ++p;
            if (*p >= '0' && *p <= '9')
            {
                pad = *p - '0';
                ++p;
            }
        }
        if (*p == 's')
        {
            const char* s = va_arg(ap, const char*);
            for (s = s ? s : "(null)"; *s; ++s)
                AppendChar(out, cap, pos, *s);
        }
        else if (*p == 'd')
        {
            int v = va_arg(ap, int);
            if (v < 0)
            {
                AppendChar(out, cap, pos, '-');
                AppendUint(out, cap, pos, static_cast<unsigned long>(-static_cast<long>(v)), 10U,
                           pad);
            }
            else
                AppendUint(out, cap, pos, static_cast<unsigned long>(v), 10U, pad);
        }
        else if (*p == 'u')
            AppendUint(out, cap, pos, va_arg(ap, unsigned int), 10U, pad);
        else if (*p == 'x' || *p == 'X')
            AppendUint(out, cap, pos, va_arg(ap, unsigned int), 16U, pad);
        else if (*p == 'p')
        {
            AppendChar(out, cap, pos, '0');
            AppendChar(out, cap, pos, 'x');
            AppendUint(out, cap, pos, reinterpret_cast<std::uintptr_t>(va_arg(ap, void*)), 16U, 0);
        }
        else if (*p == 'c')
            AppendChar(out, cap, pos, static_cast<char>(va_arg(ap, int)));
        else if (*p == '\0')
            break;
        else
            AppendChar(out, cap, pos, *p);
    }
    out[pos] = '\0';
    return pos;
}
} // namespace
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

} // namespace gbx::hardware::realizations::blob_osi_detail
