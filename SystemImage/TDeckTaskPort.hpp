/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   TDeckTaskPort.hpp
 */

#pragma once
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiExtended.hpp"

namespace gbx::system_image
{
class TDeckKernelRuntime;
[[nodiscard]] hardware::realizations::WifiOsiSchedulerHooks
MakeWorkerHooks(TDeckKernelRuntime& rt) noexcept;
[[nodiscard]] std::uint32_t CurrentCpu(void*) noexcept;
} // namespace gbx::system_image
