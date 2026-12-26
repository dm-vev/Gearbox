/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Logging.hpp
 *
 * Minimal freestanding logging types (`LogLevel`, `LogRecord`, `ILogSink`), panic hook
 * registration, and `GBX_ASSERT` / `GBX_PANIC` macros. Zero heap; panic handler slot is
 * atomically stored for safe access from fault/ISR contexts.
 */

#pragma once

#include <cstdint>
#include <string_view>

namespace gbx::foundation
{

/// @brief Severity levels for structured kernel and runtime log records.
enum class LogLevel : std::uint8_t
{
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warning = 3,
    Error = 4,
    Critical = 5,
};

struct LogRecord
{
    LogLevel level{LogLevel::Info};
    std::uint8_t core_id{0};
    std::uint16_t reserved{0};
    std::uint64_t timestamp_ns{0};
    std::string_view subsystem{};
    std::string_view message{};
};

/// @brief Abstract destination sink for formatted or binary log records.
class ILogSink
{
public:
    virtual ~ILogSink() = default;
    virtual void write_record(const LogRecord& record) noexcept = 0;
};

using PanicHandlerFn = void (*)(const char* file, std::uint32_t line, const char* expr,
                                const char* message) noexcept;

/// @brief Installs a process-wide panic callback invoked before halting or aborting.
void register_panic_handler(PanicHandlerFn handler) noexcept;
/// @brief Invokes the registered panic handler and halts (target) or aborts (host).
[[noreturn]] void trigger_panic(const char* file, std::uint32_t line, const char* expr,
                                const char* message) noexcept;

} // namespace gbx::foundation

#define GBX_ASSERT(condition, message)                                                             \
    do                                                                                             \
    {                                                                                              \
        if (!(condition))                                                                          \
        {                                                                                          \
            ::gbx::foundation::trigger_panic(__FILE__, __LINE__, #condition, message);             \
        }                                                                                          \
    } while (false)

#define GBX_PANIC(message) ::gbx::foundation::trigger_panic(__FILE__, __LINE__, "PANIC", message)
