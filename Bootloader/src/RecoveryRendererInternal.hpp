#pragma once

#include "gbx/Bootloader/RecoveryRenderer.hpp"

namespace gbx::bootloader::internal
{

const char* SlotLetter(BootSlotId slot) noexcept;
const char* SlotTag(const RecoveryRenderState& state) noexcept;
const char* HealthName(BootSlotHealthState health) noexcept;
const char* StepLabel(FastbootStepState step) noexcept;
u16 StepColor(FastbootStepState step) noexcept;
const BootEventRecord* EventFromNewest(const BootEventLog& log, usize reverseIdx) noexcept;
void AppendMegabytes(TextBuffer<40>& out, u32 bytes) noexcept;

} // namespace gbx::bootloader::internal
