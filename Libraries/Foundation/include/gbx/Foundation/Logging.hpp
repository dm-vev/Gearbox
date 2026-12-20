#pragma once

#include <cstdint>
#include <string_view>

namespace gbx::foundation {

enum class LogLevel : std::uint8_t {
  Trace = 0,
  Debug = 1,
  Info = 2,
  Warning = 3,
  Error = 4,
  Critical = 5,
};

struct LogRecord {
  LogLevel level{LogLevel::Info};
  std::uint8_t core_id{0};
  std::uint16_t reserved{0};
  std::uint64_t timestamp_ns{0};
  std::string_view subsystem{};
  std::string_view message{};
};

class ILogSink {
 public:
  virtual ~ILogSink() = default;
  virtual void write_record(const LogRecord& record) noexcept = 0;
};

using PanicHandlerFn = void (*)(const char* file, std::uint32_t line, const char* expr,
                                const char* message) noexcept;

void register_panic_handler(PanicHandlerFn handler) noexcept;
[[noreturn]] void trigger_panic(const char* file, std::uint32_t line, const char* expr,
                                const char* message) noexcept;

}  // namespace gbx::foundation

#define GBX_ASSERT(condition, message)                                           \
  do {                                                                           \
    if (!(condition)) {                                                          \
      ::gbx::foundation::trigger_panic(__FILE__, __LINE__, #condition, message); \
    }                                                                            \
  } while (false)

#define GBX_PANIC(message) ::gbx::foundation::trigger_panic(__FILE__, __LINE__, "PANIC", message)
