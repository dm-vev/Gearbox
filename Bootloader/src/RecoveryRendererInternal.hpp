/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (World0)
 * Module: GbxBootloader
 * File:   RecoveryRendererInternal.hpp
 *
 * Internal formatting and label helpers shared across RecoveryRenderer
 * translation units. Not part of the public Bootloader header surface.
 */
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
